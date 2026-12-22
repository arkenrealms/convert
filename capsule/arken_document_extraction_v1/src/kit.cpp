#include "../kit.hpp"
#include "detail.hpp"
#include <algorithm>
#include <limits>
#include <set>

namespace arken::document::v1::kit {
namespace {
constexpr std::uint64_t maximumMemberExpansion=std::uint64_t(std::numeric_limits<int>::max())-1024;

bool ValidMemberName(std::string_view name,std::size_t maximumBytes) {
    if(name.empty()||name.size()>maximumBytes||!detail::ValidUtf8(name))return false;
    for(const char c:name) {
        const auto u=std::uint8_t(c);
        if(u<0x20||u==0x7f||c=='\\')return false;
    }
    if(name.size()>=2&&name[1]==':')return false; // Drive-qualified.
    if(name.back()=='/')name.remove_suffix(1);    // Directory entry.
    for(std::size_t start=0;start<=name.size();) {
        const auto end=std::min(name.find('/',start),name.size());
        const auto segment=name.substr(start,end-start);
        if(segment.empty()||segment=="."||segment=="..")return false;
        start=end+1;
    }
    return true;
}
bool XmlChar(char32_t c) {
    return c==0x9||c==0xa||c==0xd||(c>=0x20&&c<=0xd7ff)||(c>=0xe000&&c<=0xfffd)||(c>=0x10000&&c<=0x10ffff);
}
// Returns the number of replaced units; in strict mode the first one fails.
std::uint64_t Escape(std::string& out,std::string_view text,bool attribute,bool strict) {
    std::uint64_t replaced=0;
    for(std::size_t p=0;p<text.size();) {
        char32_t c=0;
        const auto length=detail::DecodeUtf8(text,p,c);
        if(!length||!XmlChar(c)) {
            if(strict)detail::Fail(length?Error::xml_malformed:Error::xml_encoding);
            out+="\xef\xbf\xbd";
            ++replaced;
            p+=length?length:1;
            continue;
        }
        switch(c) {
            case U'&': out+="&amp;";break;
            case U'<': out+="&lt;";break;
            case U'>': out+="&gt;";break;
            case U'\r': out+="&#13;";break;
            case U'"': out+=attribute?"&quot;":"\"";break;
            case U'\'': out+=attribute?"&#39;":"'";break;
            case U'\t': out+=attribute?"&#9;":"\t";break;
            case U'\n': out+=attribute?"&#10;":"\n";break;
            default: out.append(text.substr(p,length));
        }
        p+=length;
    }
    return replaced;
}
TextResult EscapeStrict(std::string_view text,bool attribute) noexcept {
    TextResult result;
    result.error=detail::Guard([&] {
        result.text.reserve(text.size());
        Escape(result.text,text,attribute,true);
    });
    if(!result)result.text.clear();
    return result;
}
bool SameNamespace(std::string_view wanted,std::string_view actual) {return wanted==anyNamespace||wanted==actual;}
}

std::string_view Describe(Error error) noexcept {
    switch(error) {
        case Error::none: return "No error.";
        case Error::invalid_options: return "The package operation was requested with invalid limits or arguments.";
        case Error::source_limit: return "The data is larger than this operation admits.";
        case Error::text_limit: return "The extracted text exceeds its limit.";
        case Error::output_limit: return "The output would exceed its size limit.";
        case Error::allocation_failed: return "Memory allocation failed.";
        case Error::zip_not_archive: return "The file is not a ZIP archive or its end is missing.";
        case Error::zip_malformed: return "The ZIP directory and member headers are inconsistent or damaged.";
        case Error::zip_unsupported: return "The ZIP archive uses ZIP64, spanning, patch data or a compression method other than stored or deflate.";
        case Error::zip_encrypted_entry: return "The ZIP archive contains encrypted members.";
        case Error::zip_unsafe_name: return "A ZIP member name is empty, too long, absolute, traversing, not UTF-8 or contains a backslash or control character.";
        case Error::zip_duplicate_name: return "Two ZIP members have the same name (names are compared without case).";
        case Error::zip_entry_limit: return "The ZIP archive has more members than admitted.";
        case Error::zip_size_limit: return "A ZIP member or the archive's total expanded size exceeds its limit.";
        case Error::zip_crc_mismatch: return "A ZIP member does not match its CRC-32 checksum.";
        case Error::zip_corrupt_data: return "The deflate data is invalid, truncated or followed by other data.";
        case Error::xml_malformed: return "The XML is not well formed.";
        case Error::xml_doctype: return "The XML contains a DOCTYPE declaration, which is not accepted.";
        case Error::xml_encoding: return "The XML is not valid UTF-8.";
        case Error::xml_entity: return "The XML references an undefined entity.";
        case Error::xml_limit: return "The XML exceeds a depth, attribute, name, node or text limit.";
        default: return ErrorMessage(error);
    }
}

ZipLimits ZipLimitsFor(std::uint64_t maximumSourceBytes,std::uint64_t maximumExpandedBytes,std::uint64_t maximumEntries) noexcept {
    ZipLimits limits;
    limits.maximumEntries=std::uint32_t(std::min<std::uint64_t>(maximumEntries,65535));
    limits.maximumEntryCompressedBytes=maximumSourceBytes;
    limits.maximumEntryExpandedBytes=std::min(maximumExpandedBytes,maximumMemberExpansion);
    limits.maximumTotalExpandedBytes=maximumExpandedBytes;
    return limits;
}

ZipReader::ZipReader() noexcept=default;
ZipReader::~ZipReader()=default;
ZipReader::ZipReader(ZipReader&&) noexcept=default;
ZipReader& ZipReader::operator=(ZipReader&&) noexcept=default;

Error ZipReader::Open(Bytes archive,const ZipLimits& limits) noexcept {
    archive_.reset();
    members_.clear();
    byName_.clear();
    if(!limits.maximumEntries||!limits.maximumNameBytes||!limits.maximumTotalExpandedBytes
        ||limits.maximumEntryExpandedBytes>maximumMemberExpansion)return Error::invalid_options;
    const auto error=detail::Guard([&] {
        auto opened=std::make_unique<detail::ZipArchive>(archive,limits);
        const auto& entries=opened->Entries();
        members_.reserve(entries.size());
        byName_.reserve(entries.size());
        std::vector<std::string> keys;
        keys.reserve(entries.size());
        for(const auto& e:entries) {
            const auto index=members_.size();
            members_.push_back(ZipMember{e.name,e.method,e.crc,e.compressed,e.expanded,e.localOffset,e.directory,index});
            keys.push_back(detail::AsciiLower(e.name));
            if(!e.directory)byName_.push_back(std::uint32_t(index));
        }
        std::sort(byName_.begin(),byName_.end(),[&](auto a,auto b) {return keys[a]<keys[b];});
        archive_=std::move(opened);
    });
    if(error!=Error::none) {members_.clear();byName_.clear();}
    return error;
}
const ZipMember* ZipReader::FindIgnoringCase(std::string_view name) const noexcept {
    // Compares lowercased bytes without allocating; names are unique in this order.
    const auto less=[](std::string_view a,std::string_view b) {
        return std::lexicographical_compare(a.begin(),a.end(),b.begin(),b.end(),
            [](char x,char y) {return std::uint8_t(detail::AsciiLower(x))<std::uint8_t(detail::AsciiLower(y));});
    };
    const auto found=std::lower_bound(byName_.begin(),byName_.end(),name,
        [&](std::uint32_t index,std::string_view wanted) {return less(members_[index].name,wanted);});
    if(found==byName_.end()||!detail::EqualsNoCase(members_[*found].name,name))return nullptr;
    return &members_[*found];
}
const ZipMember* ZipReader::Find(std::string_view name) const noexcept {
    const auto* member=FindIgnoringCase(name);
    return member&&member->name==name?member:nullptr;
}
TextResult ZipReader::ReadText(const ZipMember& member) noexcept {
    TextResult result;
    if(!archive_||member.index>=members_.size()||members_[member.index].name!=member.name) {
        result.error=Error::invalid_options;return result;
    }
    // The archive reader allocates the declared size before expanding. Deflate yields
    // at most 1032 bytes per input byte, so a larger claim is false and costs nothing.
    const auto& declared=archive_->Entries()[member.index];
    if(declared.method==8&&declared.expanded/1032>declared.compressed) {
        result.error=Error::zip_corrupt_data;return result;
    }
    result.error=detail::Guard([&] {result.text=archive_->Read(archive_->Entries()[member.index]);});
    if(!result)result.text.clear();
    return result;
}
BytesResult ZipReader::Read(const ZipMember& member) noexcept {
    BytesResult result;
    const auto text=ReadText(member);
    result.error=text.error;
    if(!text)return result;
    result.error=detail::Guard([&] {
        const auto bytes=AsBytes(text.text);
        result.bytes.assign(bytes.begin(),bytes.end());
    });
    return result;
}

struct ZipWriter::State {
    std::vector<std::byte> archive,directory;
    std::set<std::string,std::less<>> names;
    std::uint32_t entries=0;
};
ZipWriter::ZipWriter(const ZipWriteOptions& options) noexcept:options_(options) {
    options_.maximumEntries=std::min<std::uint32_t>(options_.maximumEntries,65535);
    options_.maximumNameBytes=std::min<std::uint32_t>(options_.maximumNameBytes,65535);
    options_.maximumOutputBytes=std::min<std::uint64_t>(options_.maximumOutputBytes,0xfffffffeu);
    if(!options_.maximumEntries||!options_.maximumNameBytes||!options_.maximumOutputBytes) {error_=Error::invalid_options;return;}
    error_=detail::Guard([&] {state_=std::make_unique<State>();});
}
ZipWriter::~ZipWriter()=default;
ZipWriter::ZipWriter(ZipWriter&& other) noexcept:options_(other.options_),state_(std::move(other.state_)),error_(other.error_) {
    other.error_=Error::invalid_options;
}
ZipWriter& ZipWriter::operator=(ZipWriter&& other) noexcept {
    if(this==&other)return *this;
    options_=other.options_;
    state_=std::move(other.state_);
    error_=other.error_;
    other.error_=Error::invalid_options;
    return *this;
}

Error ZipWriter::Add(std::string_view name,Bytes data,ZipStorage storage) noexcept {
    if(error_!=Error::none)return error_;
    error_=detail::Guard([&] {
        auto& s=*state_;
        if(s.entries>=options_.maximumEntries)detail::Fail(Error::zip_entry_limit);
        if(!ValidMemberName(name,options_.maximumNameBytes))detail::Fail(Error::zip_unsafe_name);
        const bool directory=name.back()=='/';
        if(directory&&!data.empty())detail::Fail(Error::zip_unsafe_name);
        if(data.size()>=0xffffffffu)detail::Fail(Error::zip_size_limit);
        constexpr std::size_t localBytes=30,centralBytes=46,endBytes=22;
        const auto fixed=std::uint64_t(s.archive.size())+s.directory.size()+localBytes+centralBytes+endBytes+2*std::uint64_t(name.size());
        if(fixed>options_.maximumOutputBytes)detail::Fail(Error::output_limit);
        const auto room=options_.maximumOutputBytes-fixed;

        auto key=directory?name.substr(0,name.size()-1):name;
        if(!s.names.insert(options_.admitCaseVariants?std::string(key):detail::AsciiLower(key)).second)detail::Fail(Error::zip_duplicate_name);

        std::vector<std::byte> packed;
        auto payload=data;
        bool deflated=false;
        if(storage==ZipStorage::automatic&&!data.empty()) {
            auto attempt=Deflate(data,data.size()-1);
            if(attempt) {packed=std::move(attempt.bytes);payload=packed;deflated=true;}
            // Not smaller, or beyond the compressor's input bound: stored.
            else if(attempt.error!=Error::output_limit&&attempt.error!=Error::source_limit)detail::Fail(attempt.error);
        }
        if(payload.size()>room)detail::Fail(Error::output_limit);

        const auto offset=std::uint32_t(s.archive.size());
        const auto crc=Crc32(data);
        const bool ascii=std::all_of(name.begin(),name.end(),[](char c) {return std::uint8_t(c)<0x80;});
        const auto put16=[](std::vector<std::byte>& out,std::uint32_t v) {
            out.push_back(std::byte(v&0xff));out.push_back(std::byte((v>>8)&0xff));
        };
        const auto put32=[&](std::vector<std::byte>& out,std::uint32_t v) {put16(out,v&0xffff);put16(out,v>>16);};
        const auto version=std::uint32_t(deflated||directory?20:10);
        // Everything from "version needed" to the extra field length is common to both headers.
        const auto common=[&](std::vector<std::byte>& out) {
            put16(out,version);
            put16(out,ascii?0:0x0800);
            put16(out,deflated?8:0);
            put16(out,0);      // 00:00:00
            put16(out,0x0021); // 1980-01-01
            put32(out,crc);
            put32(out,std::uint32_t(payload.size()));
            put32(out,std::uint32_t(data.size()));
            put16(out,std::uint32_t(name.size()));
            put16(out,0);
        };
        const auto nameBytes=AsBytes(name);
        put32(s.archive,0x04034b50);
        common(s.archive);
        s.archive.insert(s.archive.end(),nameBytes.begin(),nameBytes.end());
        s.archive.insert(s.archive.end(),payload.begin(),payload.end());
        put32(s.directory,0x02014b50);
        put16(s.directory,20); // Made by: FAT attributes, specification 2.0.
        common(s.directory);
        put16(s.directory,0);  // Comment length.
        put16(s.directory,0);  // Disk.
        put16(s.directory,0);  // Internal attributes.
        put32(s.directory,directory?0x10:0);
        put32(s.directory,offset);
        s.directory.insert(s.directory.end(),nameBytes.begin(),nameBytes.end());
        ++s.entries;
    });
    if(error_!=Error::none)state_.reset();
    return error_;
}
Error ZipWriter::AddDirectory(std::string_view name) noexcept {
    if(error_!=Error::none)return error_;
    std::string qualified;
    error_=detail::Guard([&] {
        // An empty or over-long name fails in Add with its own reason.
        qualified.assign(name.substr(0,std::size_t(options_.maximumNameBytes)+1));
        if(!qualified.empty()&&qualified.back()!='/')qualified.push_back('/');
    });
    if(error_!=Error::none) {state_.reset();return error_;}
    return Add(qualified,Bytes{},ZipStorage::stored);
}
Error ZipWriter::AddMimetype(std::string_view mediaType) noexcept {
    if(error_!=Error::none)return error_;
    if(state_->entries||mediaType.empty()) {state_.reset();return error_=Error::invalid_options;}
    return Add("mimetype",AsBytes(mediaType),ZipStorage::stored);
}
BytesResult ZipWriter::Finish() noexcept {
    BytesResult result;
    if(error_==Error::none)error_=detail::Guard([&] {
        auto& s=*state_;
        constexpr std::size_t endBytes=22;
        // Only an archive without members reaches this unchecked.
        if(s.archive.size()+s.directory.size()+endBytes>options_.maximumOutputBytes)detail::Fail(Error::output_limit);
        const auto offset=std::uint32_t(s.archive.size()),size=std::uint32_t(s.directory.size());
        s.archive.reserve(s.archive.size()+s.directory.size()+endBytes);
        s.archive.insert(s.archive.end(),s.directory.begin(),s.directory.end());
        const auto put=[&](std::uint32_t value,int bytes) {
            for(int i=0;i<bytes;++i)s.archive.push_back(std::byte((value>>(8*i))&0xff));
        };
        put(0x06054b50,4);
        put(0,2);put(0,2);
        put(s.entries,2);put(s.entries,2);
        put(size,4);put(offset,4);
        put(0,2);
        result.bytes=std::move(s.archive);
    });
    result.error=error_;
    state_.reset();
    if(error_==Error::none)error_=Error::invalid_options; // Spent.
    return result;
}

XmlTree::XmlTree() noexcept=default;
XmlTree::~XmlTree()=default;
XmlTree::XmlTree(XmlTree&&) noexcept=default;
XmlTree& XmlTree::operator=(XmlTree&&) noexcept=default;
Error XmlTree::Parse(std::string_view xml,const XmlLimits& limits) noexcept {
    document_.reset();
    if(!limits.maximumDepth||!limits.maximumAttributes||!limits.maximumNameBytes||!limits.maximumTokenBytes
        ||!limits.maximumNodes||!limits.maximumTextBytes)return Error::invalid_options;
    return detail::Guard([&] {document_=std::make_unique<detail::XmlDocument>(detail::ParseXml(xml,limits));});
}
XmlElement XmlTree::Root() const noexcept {return document_?XmlElement(document_.get(),0):XmlElement();}

std::string_view XmlElement::Name() const noexcept {
    return document_?std::string_view(document_->elements[index_].local):std::string_view();
}
std::string_view XmlElement::Namespace() const noexcept {
    return document_?document_->Namespace(document_->elements[index_]):std::string_view();
}
bool XmlElement::Is(std::string_view name,std::string_view ns) const noexcept {
    return document_&&Name()==name&&SameNamespace(ns,Namespace());
}
std::size_t XmlElement::AttributeCount() const noexcept {return document_?document_->elements[index_].attributes.size():0;}
XmlAttribute XmlElement::AttributeAt(std::size_t index) const noexcept {
    if(index>=AttributeCount())return {};
    const auto& a=document_->elements[index_].attributes[index];
    return {document_->namespaces[a.ns],a.local,a.value};
}
std::optional<std::string_view> XmlElement::Attribute(std::string_view name,std::string_view ns) const noexcept {
    for(std::size_t i=0;i<AttributeCount();++i) {
        const auto a=AttributeAt(i);
        if(a.name==name&&SameNamespace(ns,a.ns))return a.value;
    }
    return std::nullopt;
}
XmlElement XmlElement::Parent() const noexcept {
    if(!document_)return {};
    const auto parent=document_->elements[index_].parent;
    return parent<document_->elements.size()?XmlElement(document_,parent):XmlElement();
}
std::size_t XmlElement::NodeCount() const noexcept {return document_?document_->elements[index_].children.size():0;}
XmlNode XmlElement::NodeAt(std::size_t index) const noexcept {
    if(index>=NodeCount())return {};
    const auto node=document_->elements[index_].children[index];
    if(node.text)return {XmlElement(),document_->texts[node.index]};
    return {XmlElement(document_,node.index),{}};
}
XmlElement XmlElement::Child(std::string_view name,std::string_view ns) const noexcept {
    for(std::size_t i=0;i<NodeCount();++i)
        if(const auto child=NodeAt(i).element;child.Is(name,ns))return child;
    return {};
}
std::vector<XmlElement> XmlElement::Children() const {
    std::vector<XmlElement> out;
    for(std::size_t i=0;i<NodeCount();++i)
        if(const auto child=NodeAt(i).element)out.push_back(child);
    return out;
}
std::vector<XmlElement> XmlElement::Children(std::string_view name,std::string_view ns) const {
    std::vector<XmlElement> out;
    for(std::size_t i=0;i<NodeCount();++i)
        if(const auto child=NodeAt(i).element;child.Is(name,ns))out.push_back(child);
    return out;
}
std::string XmlElement::Text() const {
    std::string out;
    for(std::size_t i=0;i<NodeCount();++i)out+=NodeAt(i).text;
    return out;
}
std::string XmlElement::DeepText() const {
    std::string out;
    struct Position {XmlElement element;std::size_t next;};
    std::vector<Position> open{{*this,0}}; // Explicit stack: depth is bounded by XmlLimits.
    while(!open.empty()) {
        auto& top=open.back();
        if(top.next>=top.element.NodeCount()) {open.pop_back();continue;}
        const auto node=top.element.NodeAt(top.next++);
        if(node.element)open.push_back({node.element,0});
        else out+=node.text;
    }
    return out;
}

TextResult EscapeXmlText(std::string_view text) noexcept {return EscapeStrict(text,false);}
TextResult EscapeXmlAttribute(std::string_view value) noexcept {return EscapeStrict(value,true);}
std::uint64_t AppendXmlText(std::string& out,std::string_view text) {return Escape(out,text,false,false);}
std::uint64_t AppendXmlAttribute(std::string& out,std::string_view value) {return Escape(out,value,true,false);}
}
