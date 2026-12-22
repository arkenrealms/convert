#include "arken_document_extraction_v1/kit.hpp"
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <new>
#include <type_traits>

namespace doc=arken::document::v1;
namespace kit=arken::document::v1::kit;
using doc::Error;
using Buffer=std::vector<std::byte>;

// Records the largest single request, to show that false size claims are not honoured.
static std::size_t largestAllocation=0;
void* operator new(std::size_t size) {
    largestAllocation=std::max(largestAllocation,size);
    if(void* p=std::malloc(size?size:1))return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept {std::free(p);}
void operator delete(void* p,std::size_t) noexcept {std::free(p);}

namespace {
int failures=0;
long mutationRounds=6000;

void Expect(bool ok,std::string_view what) {
    if(ok)return;
    ++failures;
    std::cerr<<"FAIL: "<<what<<"\n";
}
void ExpectError(Error got,Error want,std::string_view what) {
    if(got==want)return;
    ++failures;
    std::cerr<<"FAIL: "<<what<<": got "<<doc::ErrorCode(got)<<", want "<<doc::ErrorCode(want)<<"\n";
}
std::uint64_t Next(std::uint64_t& state) {
    state^=state<<13;state^=state>>7;state^=state<<17;
    return state;
}
std::string Noise(std::size_t size,std::uint64_t seed) {
    std::string out(size,'\0');
    for(auto& c:out)c=char(Next(seed)>>24);
    return out;
}
// Text with the redundancy of package XML.
std::string Markup(std::size_t size) {
    std::string out;
    for(std::size_t i=0;out.size()<size;++i)
        out+="<w:p w:rsidR=\"00A"+std::to_string(i*2654435761u%9973)+"\"><w:r><w:t>Paragraph "+std::to_string(i)+"</w:t></w:r></w:p>";
    out.resize(size);
    return out;
}
Buffer Bytes(std::string_view text) {const auto b=kit::AsBytes(text);return {b.begin(),b.end()};}
Buffer Hex(std::string_view digits) {
    const auto nibble=[](char c) {return c<='9'?c-'0':c-'a'+10;};
    Buffer out;
    for(std::size_t i=0;i+1<digits.size();i+=2)out.push_back(std::byte(nibble(digits[i])*16+nibble(digits[i+1])));
    return out;
}
std::uint32_t Le(const Buffer& b,std::size_t at,int bytes) {
    std::uint32_t v=0;
    for(int i=bytes;i-->0;)v=(v<<8)|std::to_integer<std::uint32_t>(b.at(at+std::size_t(i)));
    return v;
}
void Poke(Buffer& b,std::size_t at,std::uint32_t v,int bytes) {
    for(int i=0;i<bytes;++i)b.at(at+std::size_t(i))=std::byte((v>>(8*i))&0xff);
}

// ---- CRC-32 and deflate ----

void CrcTests() {
    Expect(kit::Crc32({})==0,"CRC-32 of nothing");
    Expect(kit::Crc32(kit::AsBytes("123456789"))==0xcbf43926u,"CRC-32 check value");
    const auto noise=Noise(1000,3);
    const auto whole=kit::Crc32(kit::AsBytes(noise));
    for(std::size_t cut=0;cut<=noise.size();cut+=37) {
        const std::string_view all(noise);
        Expect(kit::Crc32(kit::AsBytes(all.substr(cut)),kit::Crc32(kit::AsBytes(all.substr(0,cut))))==whole,"running CRC-32");
    }
}
void RoundTrip(const std::string& text,std::string_view what) {
    const auto packed=kit::Deflate(kit::AsBytes(text),1ull<<32);
    Expect(bool(packed),what);
    const auto plain=kit::Inflate(packed.bytes,text.size());
    ExpectError(plain.error,Error::none,what);
    Expect(kit::AsText(plain.bytes)==text&&plain.consumed==packed.bytes.size(),what);
    if(text.empty())return;
    const auto tight=kit::Inflate(packed.bytes,text.size()-1);
    ExpectError(tight.error,Error::output_limit,"one byte below the exact expansion bound");
    Expect(tight.bytes.empty()&&!tight.consumed,"a failed inflate carries nothing");
    ExpectError(kit::Deflate(kit::AsBytes(text),packed.bytes.size()).error,Error::none,"exact deflate bound");
    ExpectError(kit::Deflate(kit::AsBytes(text),packed.bytes.size()-1).error,Error::output_limit,"deflate bound");
}
void DeflateTests() {
    for(std::size_t size=0;size<=70;++size) {
        RoundTrip(std::string(size,'a'),"short run round trip");
        RoundTrip(Noise(size,size+1),"short noise round trip");
    }
    for(const std::size_t size:{255u,256u,257u,258u,259u,260u,32766u,32767u,32768u,32769u,65535u,65536u,65537u,131072u,400000u}) {
        RoundTrip(std::string(size,'\0'),"run round trip");
        RoundTrip(Noise(size,size),"noise round trip");
        RoundTrip(Markup(size),"markup round trip");
    }
    // Matches at the edge of the 32 KiB window.
    for(const std::size_t gap:{32765u,32766u,32767u,32768u,32769u}) {
        const auto unit=Noise(gap,99);
        RoundTrip(unit+unit+unit,"window edge round trip");
    }
    const auto markup=Markup(200000);
    Expect(kit::Deflate(kit::AsBytes(markup),markup.size()).bytes.size()<markup.size()/4,"markup compresses");
    ExpectError(kit::Deflate({},1).error,Error::output_limit,"empty stream needs two bytes");
    // The size is checked before the bytes are touched.
    const std::byte one{};
    ExpectError(kit::Deflate(kit::Bytes(&one,std::size_t(kit::maximumDeflateSourceBytes)+1),1).error,Error::source_limit,"deflate source bound");
}
void InflateTests() {
    // zlib streams (CPython zlib.compressobj, wbits -15).
    const auto stored=Hex("0105fffaff68656c6c6f"); // Hand-made: wrong LEN complement.
    ExpectError(kit::Inflate(stored,100).error,Error::zip_corrupt_data,"stored block length check");
    const auto good=kit::Inflate(Hex("010500faff68656c6c6f"),5);
    Expect(good&&kit::AsText(good.bytes)=="hello","stored block");
    const auto fixed=kit::Inflate(Hex("cb48cdc9c95728cf2fca49010000"),100,true);
    Expect(fixed&&kit::AsText(fixed.bytes)=="hello world","fixed Huffman block");
    ExpectError(kit::Inflate({},100).error,Error::zip_corrupt_data,"empty input");
    ExpectError(kit::Inflate(Hex("07"),100).error,Error::zip_corrupt_data,"reserved block type");
    // Two stored blocks: the second crosses the bound although the first fits.
    ExpectError(kit::Inflate(Hex("000500faff68656c6c6f010500faff68656c6c6f"),7).error,Error::output_limit,"stored block beyond the bound");

    const auto text=Markup(300000);
    auto packed=kit::Deflate(kit::AsBytes(text),1u<<20).bytes;
    for(std::size_t cut=0;cut<packed.size();cut+=1+packed.size()/1500)
        ExpectError(kit::Inflate(kit::Bytes(packed).first(cut),1u<<20).error,Error::zip_corrupt_data,"truncated stream");
    const auto exact=packed.size();
    packed.push_back(std::byte{0});
    ExpectError(kit::Inflate(packed,1u<<20).error,Error::zip_corrupt_data,"trailing byte rejected by default");
    for(int i=0;i<40;++i)packed.push_back(std::byte{0xff});
    const auto trailing=kit::Inflate(packed,1u<<20,true);
    Expect(trailing&&trailing.consumed==exact&&kit::AsText(trailing.bytes)==text,"trailing bytes admitted and located");

    // A bomb stops at the bound and a huge bound does not allocate for a tiny stream.
    const std::string zeros(32u<<20,'\0');
    const auto bomb=kit::Deflate(kit::AsBytes(zeros),1u<<20);
    Expect(bool(bomb),"bomb built");
    ExpectError(kit::Inflate(bomb.bytes,1u<<20).error,Error::output_limit,"bomb stops at the bound");
    Expect(kit::Inflate(bomb.bytes,zeros.size()).bytes.size()==zeros.size(),"bomb within an explicit bound");
    const auto tiny=kit::Inflate(Hex("010500faff68656c6c6f"),~0ull);
    Expect(tiny&&tiny.bytes.capacity()<4096,"output memory follows the output");
}

// ---- ZIP ----

Buffer SampleArchive() {
    kit::ZipWriter writer;
    writer.AddMimetype("application/epub+zip");
    writer.AddDirectory("META-INF");
    writer.Add("META-INF/container.xml",Markup(5000));
    writer.Add("OEBPS/\xc3\xa9t\xc3\xa9 \xe6\x97\xa5\xe6\x9c\xac.xhtml",Markup(900));
    writer.Add("noise.bin",Noise(700,5));
    writer.Add("empty.txt","");
    writer.Add("raw.xml",Markup(600),kit::ZipStorage::stored);
    auto result=writer.Finish();
    ExpectError(result.error,Error::none,"sample archive");
    return std::move(result.bytes);
}
void WriterTests() {
    const auto archive=SampleArchive();
    Expect(kit::AsText(archive).substr(0,58)==std::string_view("PK\x03\x04\x0a\0\0\0\0\0\0\0\x21\0\x6f\x61\xab\x2c\x14\0\0\0\x14\0\0\0\x08\0\0\0mimetypeapplication/epub+zip",58),
        "mimetype member is byte exact at offset 0");
    kit::ZipReader reader;
    ExpectError(reader.Open(archive),Error::none,"reader opens writer output");
    const auto& members=reader.Members();
    Expect(members.size()==7,"member count");
    if(members.size()!=7)return;
    const char* names[]={"mimetype","META-INF/","META-INF/container.xml","OEBPS/\xc3\xa9t\xc3\xa9 \xe6\x97\xa5\xe6\x9c\xac.xhtml","noise.bin","empty.txt","raw.xml"};
    const int methods[]={0,0,8,8,0,0,0};
    const std::string contents[]={"application/epub+zip","",Markup(5000),Markup(900),Noise(700,5),"",Markup(600)};
    for(std::size_t i=0;i<7;++i) {
        Expect(members[i].name==names[i]&&members[i].index==i,"member name and order");
        Expect(members[i].method==methods[i],"member method");
        Expect(members[i].directory==(i==1),"directory flag");
        const auto text=reader.ReadText(members[i]);
        Expect(text&&text.text==contents[i],"member content");
        const auto bytes=reader.Read(members[i]);
        Expect(bytes&&kit::AsText(bytes.bytes)==contents[i]&&kit::Crc32(bytes.bytes)==members[i].crc32,"member bytes and CRC-32");
        const auto at=std::size_t(members[i].headerOffset);
        Expect(Le(archive,at+6,2)==(i==3?0x0800u:0u),"UTF-8 flag exactly for non-ASCII names, no descriptor");
        Expect(Le(archive,at+10,4)==0x00210000u,"fixed timestamp");
        Expect(Le(archive,at+28,2)==0,"no extra field");
    }
    Expect(members[0].headerOffset==0,"mimetype is physically first");

    // Lookup.
    Expect(reader.Find("noise.bin")==&members[4]&&!reader.Find("NOISE.bin"),"exact lookup");
    Expect(reader.FindIgnoringCase("NOISE.bin")==&members[4]&&reader.FindIgnoringCase("meta-inf/CONTAINER.xml")==&members[2],"caseless lookup");
    Expect(!reader.Find("META-INF/")&&!reader.Find("META-INF")&&!reader.Find("")&&!reader.Find("zzz"),"directories and unknown names are not found");
    ExpectError(reader.Read(kit::ZipMember{}).error,Error::invalid_options,"foreign member");
    auto moved=std::move(reader);
    Expect(moved.Find("raw.xml")&&moved.Read(*moved.Find("raw.xml")),"a moved reader still reads");
    ExpectError(moved.Open(kit::AsBytes("not a zip archive, only text")),Error::zip_not_archive,"not an archive");
    Expect(moved.Members().empty()&&!moved.Find("raw.xml"),"failed open leaves nothing open");

    // Names.
    for(const std::string_view bad:{std::string_view(""),std::string_view("/abs"),std::string_view("a//b"),std::string_view("../x"),
            std::string_view("a/../b"),std::string_view("./a"),std::string_view("a/."),std::string_view("a\\b"),std::string_view("C:x"),
            std::string_view("a\0b",3),std::string_view("a\nb"),std::string_view("\xff"),std::string_view("\xc0\xaf"),std::string_view("/"),std::string_view("a//")}) {
        kit::ZipWriter writer;
        ExpectError(writer.Add(bad,""),Error::zip_unsafe_name,"unsafe name");
        ExpectError(writer.Finish().error,Error::zip_unsafe_name,"failure is sticky");
    }
    const auto addTwo=[](std::string_view a,std::string_view b,bool variants) {
        kit::ZipWriteOptions options;options.admitCaseVariants=variants;
        kit::ZipWriter writer(options);
        writer.Add(a,"");
        return writer.Add(b,"");
    };
    ExpectError(addTwo("a.xml","a.xml",false),Error::zip_duplicate_name,"duplicate");
    ExpectError(addTwo("a.xml","A.XML",false),Error::zip_duplicate_name,"case-insensitive duplicate");
    ExpectError(addTwo("a.xml","A.XML",true),Error::none,"case variants when admitted");
    ExpectError(addTwo("a.xml","a.xml",true),Error::zip_duplicate_name,"exact duplicate always rejected");
    ExpectError(addTwo("a","a/",true),Error::zip_duplicate_name,"file and directory of one name");
    {kit::ZipWriter writer;ExpectError(writer.Add("dir/","data"),Error::zip_unsafe_name,"directory with content");}
    {kit::ZipWriter writer;ExpectError(writer.AddDirectory(""),Error::zip_unsafe_name,"empty directory name");}

    // Life cycle.
    {
        kit::ZipWriter writer;
        writer.Add("a","");
        ExpectError(writer.AddMimetype("x/y"),Error::invalid_options,"mimetype must be first");
    }
    {
        kit::ZipWriter writer;
        const auto empty=writer.Finish();
        Expect(empty&&empty.bytes.size()==22,"empty archive");
        kit::ZipReader none;
        Expect(none.Open(empty.bytes)==Error::none&&none.Members().empty(),"empty archive reads");
        ExpectError(writer.Add("a",""),Error::invalid_options,"use after Finish");
        ExpectError(writer.Finish().error,Error::invalid_options,"second Finish");
    }
    {
        kit::ZipWriter writer;
        writer.Add("a","1");
        kit::ZipWriter other(std::move(writer));
        other.Add("b","2");
        kit::ZipWriter third;
        third=std::move(other);
        const auto result=third.Finish();
        kit::ZipReader two;
        Expect(result&&two.Open(result.bytes)==Error::none&&two.Members().size()==2,"moved writer continues");
    }
    static_assert(!std::is_copy_constructible_v<kit::ZipWriter>);
}
void LimitTests() {
    // Entry counts: the writer's maximum is 65535; this reader treats that count as ZIP64.
    for(const std::uint32_t count:{65534u,65535u}) {
        kit::ZipWriter writer;
        for(std::uint32_t i=0;i<count;++i)writer.Add(std::to_string(i),"");
        ExpectError(writer.Status(),Error::none,"entries up to the bound");
        if(count==65535) {
            ExpectError(writer.Add("more",""),Error::zip_entry_limit,"65536th entry");
            continue;
        }
        const auto archive=writer.Finish();
        kit::ZipReader reader;
        ExpectError(reader.Open(archive.bytes,kit::ZipLimitsFor(1u<<30,1u<<30)),Error::none,"65534 entries read back");
        ExpectError(reader.Open(archive.bytes,kit::ZipLimitsFor(1u<<30,1u<<30,65533)),Error::zip_entry_limit,"reader entry limit");
    }
    {
        kit::ZipWriteOptions options;options.maximumEntries=2;
        kit::ZipWriter writer(options);
        writer.Add("a","");writer.Add("b","");
        ExpectError(writer.Status(),Error::none,"entry limit reached");
        ExpectError(writer.Add("c",""),Error::zip_entry_limit,"entry limit exceeded");
    }
    {
        kit::ZipWriteOptions options;options.maximumNameBytes=4;
        kit::ZipWriter writer(options);
        ExpectError(writer.Add("abcd",""),Error::none,"name at its limit");
        ExpectError(writer.Add("abcde",""),Error::zip_unsafe_name,"name beyond its limit");
        kit::ZipWriter other(options);
        ExpectError(other.AddDirectory("abc"),Error::none,"directory name at its limit");
        ExpectError(other.AddDirectory("wxyz"),Error::zip_unsafe_name,"directory name beyond its limit");
    }
    for(int which=0;which<3;++which) {
        kit::ZipWriteOptions options;
        if(which==0)options.maximumEntries=0;
        if(which==1)options.maximumNameBytes=0;
        if(which==2)options.maximumOutputBytes=0;
        kit::ZipWriter writer(options);
        ExpectError(writer.Add("a",""),Error::invalid_options,"zero limit");
    }
    // Output bound: exact size passes, one byte less fails at the member that crosses it.
    const auto build=[](std::uint64_t maximum) {
        kit::ZipWriteOptions options;options.maximumOutputBytes=maximum;
        kit::ZipWriter writer(options);
        writer.Add("a.xml",Markup(3000));
        writer.Add("b.bin",Noise(500,1));
        return writer.Finish();
    };
    const auto size=build(1u<<20).bytes.size();
    ExpectError(build(size).error,Error::none,"exact output bound");
    for(const auto less:{size-1,size/2,std::size_t(100),std::size_t(21),std::size_t(1)}) {
        const auto result=build(less);
        ExpectError(result.error,Error::output_limit,"output bound");
        Expect(result.bytes.empty(),"a failed archive carries nothing");
    }
    {
        kit::ZipWriteOptions options;options.maximumOutputBytes=21;
        kit::ZipWriter writer(options);
        ExpectError(writer.Finish().error,Error::output_limit,"empty archive bound");
    }
    if constexpr(sizeof(std::size_t)>4) {
        // The size is checked before the bytes are touched.
        const std::byte one{};
        kit::ZipWriter writer;
        ExpectError(writer.Add("big",kit::Bytes(&one,std::size_t(0xffffffffull))),Error::zip_size_limit,"4 GiB member");
    }
    // Reader budgets.
    const auto archive=build(1u<<20).bytes;
    const auto open=[&](auto&& change) {
        doc::ZipLimits limits;change(limits);
        kit::ZipReader reader;
        if(const auto e=reader.Open(archive,limits);e!=Error::none)return e;
        for(const auto& m:reader.Members())if(const auto r=reader.Read(m);!r)return r.error;
        return Error::none;
    };
    ExpectError(open([](auto& l) {l.maximumTotalExpandedBytes=3500;}),Error::none,"total expansion bound");
    ExpectError(open([](auto& l) {l.maximumTotalExpandedBytes=3499;}),Error::zip_size_limit,"total expansion bound exceeded");
    ExpectError(open([](auto& l) {l.maximumEntryExpandedBytes=3000;}),Error::none,"member expansion bound");
    ExpectError(open([](auto& l) {l.maximumEntryExpandedBytes=2999;}),Error::zip_size_limit,"member expansion bound exceeded");
    ExpectError(open([](auto& l) {l.maximumEntryCompressedBytes=499;}),Error::zip_size_limit,"member compressed bound");
    ExpectError(open([](auto& l) {l.maximumNameBytes=4;}),Error::zip_unsafe_name,"reader name bound");
    ExpectError(open([](auto& l) {l.maximumEntries=0;}),Error::invalid_options,"zero reader limit");
    ExpectError(open([](auto& l) {l.maximumEntryExpandedBytes=~0ull;}),Error::invalid_options,"unsupported member bound");
    ExpectError(open([](auto& l) {l=kit::ZipLimitsFor(~0ull,~0ull,~0ull);}),Error::none,"unbounded budgets are clamped");
}
void ReaderTests() {
    const auto good=SampleArchive();
    const auto openError=[](const Buffer& bytes) {kit::ZipReader r;return r.Open(bytes);};
    kit::ZipReader reader;
    ExpectError(reader.Open(good),Error::none,"baseline");
    const auto at=std::size_t(reader.Members()[2].headerOffset);
    const auto end=good.size()-22;
    const auto central=std::size_t(Le(good,end+16,4));
    // Offsets within the central record of the first member.
    auto bytes=good;Poke(bytes,central+10,12,2);Poke(bytes,8,12,2);
    ExpectError(openError(bytes),Error::zip_unsupported,"bzip2 method");
    bytes=good;Poke(bytes,central+8,1,2);
    ExpectError(openError(bytes),Error::zip_encrypted_entry,"encrypted member");
    bytes=good;Poke(bytes,end+10,0xffff,2);
    ExpectError(openError(bytes),Error::zip_unsupported,"ZIP64 marker");
    bytes=good;Poke(bytes,at+18,1,4);
    ExpectError(openError(bytes),Error::zip_malformed,"local and central sizes disagree");
    bytes=good;Poke(bytes,central+42,std::uint32_t(at),4);
    ExpectError(openError(bytes),Error::zip_malformed,"two records share one member");
    bytes=good;bytes.push_back(std::byte{0});
    ExpectError(openError(bytes),Error::zip_not_archive,"trailing byte");
    // Content damage appears when the member is read.
    bytes=good;bytes[38]^=std::byte{1};
    ExpectError(reader.Open(bytes),Error::none,"damaged content opens");
    const auto damaged=reader.Read(reader.Members()[0]);
    ExpectError(damaged.error,Error::zip_crc_mismatch,"CRC-32 mismatch");
    Expect(damaged.bytes.empty(),"a failed read carries nothing");
    // A declared size deflate cannot reach is refused before that size is allocated.
    kit::ZipWriter zeros;
    zeros.Add("z",std::string(3000000,'\0'));
    auto claim=zeros.Finish().bytes;
    ExpectError(reader.Open(claim),Error::none,"highly compressed member opens");
    Expect(reader.Read(reader.Members()[0]).bytes.size()==3000000,"highly compressed member reads");
    const auto claimCentral=std::size_t(Le(claim,claim.size()-6,4));
    Poke(claim,22,0x7f000000,4);Poke(claim,claimCentral+24,0x7f000000,4);
    ExpectError(reader.Open(claim,kit::ZipLimitsFor(1u<<30,0x7fffffff)),Error::none,"impossible claim opens");
    largestAllocation=0;
    ExpectError(reader.Read(reader.Members()[0]).error,Error::zip_corrupt_data,"impossible declared size");
    Expect(largestAllocation<(1u<<20),"impossible declared size is not allocated");
    for(std::size_t cut=0;cut<good.size();++cut) {
        kit::ZipReader r;
        Expect(r.Open(kit::Bytes(good).first(cut))!=Error::none,"truncated archive");
    }
}
void DeterminismTests() {
    const auto first=SampleArchive();
    Expect(first==SampleArchive(),"same calls, same archive");
    // Pinned: any change of the header fields or of the compressor shows here.
    const auto digest=kit::Crc32(first);
    constexpr std::uint32_t pinned=0x00091fa9u;
    if(digest==pinned)return;
    ++failures;
    std::cerr<<"FAIL: pinned archive bytes: got CRC-32 0x"<<std::hex<<digest<<std::dec<<", "<<first.size()<<" bytes\n";
}

// ---- XML ----

void XmlTests() {
    constexpr std::string_view source=
        "\xef\xbb\xbf<?xml version=\"1.0\" encoding=\"UTF-8\"?><!-- c --><r xmlns=\"urn:d\" xmlns:x=\"urn:x\" a=\"1\" x:a=\"2\" b='&lt;&#x41;&quot;'>"
        "one<x:k/>two<![CDATA[<&>]]><k i=\"0\">in<b>ner</b></k><k i=\"1\" xmlns=\"\"/>&amp;</r>";
    kit::XmlTree tree;
    Expect(!tree.Root(),"nothing parsed yet");
    ExpectError(tree.Parse(source),Error::none,"parse");
    const auto root=tree.Root();
    Expect(root&&root.Name()=="r"&&root.Namespace()=="urn:d"&&!root.Parent(),"root");
    Expect(root.Is("r")&&root.Is("r","urn:d")&&!root.Is("r","")&&!root.Is("q"),"name test");
    Expect(root.AttributeCount()==3&&root.Attribute("a")=="1"&&root.Attribute("a","")=="1"&&root.Attribute("a","urn:x")=="2","attributes by namespace");
    Expect(root.Attribute("b")=="<A\""&&!root.Attribute("c"),"attribute values");
    Expect(root.AttributeAt(1).ns=="urn:x"&&root.AttributeAt(1).name=="a"&&root.AttributeAt(3).name.empty(),"attribute enumeration");
    Expect(root.Text()=="onetwo<&>&"&&root.DeepText()=="onetwo<&>inner&","text access");
    Expect(root.NodeCount()==7&&root.NodeAt(0).text=="one"&&!root.NodeAt(0).element&&root.NodeAt(1).element.Name()=="k","node order");
    Expect(!root.NodeAt(7).element&&root.NodeAt(7).text.empty(),"node index out of range");
    Expect(root.Child("k").Namespace()=="urn:x"&&root.Child("k","urn:d").Attribute("i")=="0"&&root.Child("k","").Attribute("i")=="1","child by namespace");
    Expect(root.Children().size()==3&&root.Children("k").size()==3&&root.Children("k","urn:d").size()==1&&root.Children("z").empty(),"children");
    Expect(root.Child("k","urn:d").Parent()==root&&root.Child("k","urn:d").Child("b").Text()=="ner","navigation");
    const auto absent=root.Child("no").Child("such").Parent();
    Expect(!absent&&absent.Name().empty()&&absent.Text().empty()&&absent.DeepText().empty()&&!absent.Attribute("x")&&absent.Children().empty()&&!absent.Is(""),"absent elements chain");
    auto moved=std::move(tree);
    Expect(moved.Root()==root&&root.Name()=="r","handles survive a tree move");

    const auto parse=[](std::string_view text,const doc::XmlLimits& limits={}) {kit::XmlTree t;const auto e=t.Parse(text,limits);Expect((e==Error::none)==bool(t.Root()),"a failed parse has no root");return e;};
    ExpectError(parse(""),Error::xml_malformed,"empty document");
    ExpectError(parse("<a>"),Error::xml_malformed,"unclosed");
    ExpectError(parse("<a></b>"),Error::xml_malformed,"mismatched");
    ExpectError(parse("<!DOCTYPE a><a/>"),Error::xml_doctype,"DOCTYPE");
    ExpectError(parse("<a>&nbsp;</a>"),Error::xml_entity,"undefined entity");
    ExpectError(parse("<a>\xff</a>"),Error::xml_encoding,"invalid UTF-8");
    ExpectError(parse("<p:a/>"),Error::xml_malformed,"undeclared prefix");
    for(std::size_t cut=0;cut<source.size();++cut)Expect(parse(source.substr(0,cut))!=Error::none,"truncated XML");
    doc::XmlLimits limits;
    limits.maximumDepth=2;
    ExpectError(parse("<a><b/></a>",limits),Error::none,"depth at its limit");
    ExpectError(parse("<a><b><c/></b></a>",limits),Error::xml_limit,"depth limit");
    limits={};limits.maximumNodes=3;
    ExpectError(parse("<a>t<b/></a>",limits),Error::none,"nodes at their limit");
    ExpectError(parse("<a>t<b/>t</a>",limits),Error::xml_limit,"node limit");
    limits={};limits.maximumAttributes=1;
    ExpectError(parse("<a b='' c=''/>",limits),Error::xml_limit,"attribute limit");
    limits={};limits.maximumTextBytes=3;
    ExpectError(parse("<a>abc</a>",limits),Error::none,"text at its limit");
    ExpectError(parse("<a>abcd</a>",limits),Error::xml_limit,"text limit");
    limits={};limits.maximumNodes=0;
    ExpectError(parse("<a/>",limits),Error::invalid_options,"zero limit");
}
void EscapeTests() {
    Expect(kit::EscapeXmlText("a<b>&\"'\r\n\t]]>").text=="a&lt;b&gt;&amp;\"'&#13;\n\t]]&gt;","text escaping");
    Expect(kit::EscapeXmlAttribute("a<b>&\"'\r\n\t").text=="a&lt;b&gt;&amp;&quot;&#39;&#13;&#10;&#9;","attribute escaping");
    ExpectError(kit::EscapeXmlText(std::string_view("a\0",2)).error,Error::xml_malformed,"NUL is not XML");
    ExpectError(kit::EscapeXmlText("\x1f").error,Error::xml_malformed,"control is not XML");
    ExpectError(kit::EscapeXmlText("\xef\xbf\xbe").error,Error::xml_malformed,"U+FFFE is not XML");
    ExpectError(kit::EscapeXmlAttribute("\xed\xa0\x80").error,Error::xml_encoding,"surrogate");
    Expect(kit::EscapeXmlText("ok\x01").text.empty(),"a failed escape carries nothing");
    std::string out="<a>";
    Expect(kit::AppendXmlText(out,"x\x01<\xff\xef\xbf\xbf")==3&&out=="<a>x\xef\xbf\xbd&lt;\xef\xbf\xbd\xef\xbf\xbd","replacements are counted");
    // Whatever is written comes back exactly, in text and in both quote styles.
    std::uint64_t seed=11;
    for(int round=0;round<400;++round) {
        std::string value;
        for(auto n=Next(seed)%40;n-->0;) {
            constexpr std::string_view pieces[]={"&","<",">","\"","'","\r","\n","\r\n","\t"," ","]]>","a","&amp;","\xc3\xa9","\xf0\x9f\x98\x80","\xef\xbf\xbd","\x7f"};
            value+=pieces[Next(seed)%std::size(pieces)];
        }
        const auto attribute=kit::EscapeXmlAttribute(value).text;
        kit::XmlTree tree;
        ExpectError(tree.Parse("<a b=\""+attribute+"\" c='"+attribute+"'>"+kit::EscapeXmlText(value).text+"</a>"),Error::none,"escaped values parse");
        Expect(tree.Root().Attribute("b")==value&&tree.Root().Attribute("c")==value&&tree.Root().Text()==value,"escaped values return exactly");
    }
}
void DescribeTests() {
    for(std::uint32_t e=0;e<=std::uint32_t(Error::rtf_limit);++e) {
        const auto text=kit::Describe(Error(e));
        Expect(!text.empty()&&text.back()=='.',"every error has a sentence");
        if(e<std::uint32_t(Error::docx_encrypted))Expect(text.find("DOCX")==std::string_view::npos,"kit messages are format neutral");
    }
}
void MutationTests() {
    std::uint64_t seed=0x9e3779b97f4a7c15ull;
    const auto archive=SampleArchive();
    const auto stream=kit::Deflate(kit::AsBytes(Markup(3000)),1u<<20).bytes;
    const std::string xml="<?xml version=\"1.0\"?><r xmlns:x=\"urn:x\" a=\"1&amp;\"><x:k b='2'>t&#65;<![CDATA[c]]></x:k><!--c--><?p i?></r>";
    std::size_t opened=0,rejected=0,inflated=0,corrupt=0,parsed=0,malformed=0;
    const auto mutate=[&](Buffer bytes) {
        for(auto edits=1+Next(seed)%4;edits-->0&&!bytes.empty();) {
            const auto p=std::size_t(Next(seed)%bytes.size());
            switch(Next(seed)%4) {
                case 0: bytes[p]=std::byte(Next(seed)&0xff);break;
                case 1: bytes[p]^=std::byte(1u<<(Next(seed)%8));break;
                case 2: bytes.erase(bytes.begin()+std::ptrdiff_t(p));break;
                default: bytes.insert(bytes.begin()+std::ptrdiff_t(p),std::byte(Next(seed)&0xff));break;
            }
        }
        return bytes;
    };
    for(long round=0;round<mutationRounds;++round) {
        const auto zip=mutate(archive);
        kit::ZipReader reader;
        if(reader.Open(zip)==Error::none) {
            ++opened;
            for(const auto& m:reader.Members()) {
                const auto r=reader.Read(m);
                Expect(r?r.bytes.size()==m.expandedBytes&&kit::Crc32(r.bytes)==m.crc32:r.bytes.empty(),"mutated member is verified or refused");
            }
        } else {
            ++rejected;
        }
        const auto raw=kit::Inflate(mutate(stream),20000,true);
        if(raw) {++inflated;Expect(raw.bytes.size()<=20000,"bounded output");}
        else ++corrupt;
        kit::XmlTree tree;
        if(tree.Parse(kit::Bytes(mutate(Bytes(xml))))==Error::none) {++parsed;(void)tree.Root().DeepText();}
        else ++malformed;
    }
    Expect(opened&&rejected&&inflated&&corrupt&&parsed&&malformed,"mutations exercise both outcomes");
}

// ---- Oracle modes used by kit_oracle.py ----

Buffer Load(const char* path) {
    std::ifstream file(path,std::ios::binary);
    if(!file) {std::cerr<<"cannot read "<<path<<"\n";std::exit(2);}
    const std::string text{std::istreambuf_iterator<char>(file),{}};
    return Bytes(text);
}
int Save(const char* path,const Buffer& bytes) {
    std::ofstream file(path,std::ios::binary);
    file.write(reinterpret_cast<const char*>(bytes.data()),std::streamsize(bytes.size()));
    return file?0:2;
}
int Refuse(Error error) {std::cout<<"error "<<doc::ErrorCode(error)<<"\n";return 3;}
// Canonical event text of an element tree; the Python side derives the same from expat.
std::string Canonical(const kit::XmlElement& root) {
    std::string out;
    struct Position {kit::XmlElement element;std::size_t next;};
    std::vector<Position> open;
    const auto start=[&](const kit::XmlElement& e) {
        out+="\n(";out+=e.Namespace();out+="|";out+=e.Name();
        std::vector<std::string> attributes;
        for(std::size_t i=0;i<e.AttributeCount();++i) {
            const auto a=e.AttributeAt(i);
            attributes.push_back("\n@"+std::string(a.ns)+"|"+std::string(a.name)+"="+std::string(a.value));
        }
        std::sort(attributes.begin(),attributes.end());
        for(const auto& a:attributes)out+=a;
        out+="\n-";
        open.push_back({e,0});
    };
    start(root);
    while(!open.empty()) {
        auto& top=open.back();
        if(top.next>=top.element.NodeCount()) {open.pop_back();out+="\n)\n-";continue;}
        const auto node=top.element.NodeAt(top.next++);
        if(node.element)start(node.element);
        else out+=node.text;
    }
    return out;
}
int Mode(int argc,char** argv) {
    const std::string_view mode=argv[1];
    if(mode=="emit"&&argc==3) return Save(argv[2],SampleArchive());
    if(mode=="deflate"&&argc==4) {
        const auto r=kit::Deflate(Load(argv[2]),1ull<<31);
        return r?Save(argv[3],r.bytes):Refuse(r.error);
    }
    if(mode=="inflate"&&argc==4) {
        const auto r=kit::Inflate(Load(argv[2]),1ull<<30);
        return r?Save(argv[3],r.bytes):Refuse(r.error);
    }
    if((mode=="list"&&argc==3)||(mode=="rewrite"&&argc==4)) {
        const auto bytes=Load(argv[2]);
        const auto limits=kit::ZipLimitsFor(1u<<30,1u<<30);
        kit::ZipReader reader;
        if(const auto e=reader.Open(bytes,limits);e!=Error::none)return Refuse(e);
        kit::ZipWriteOptions options;options.maximumOutputBytes=1u<<30;
        kit::ZipWriter writer(options);
        for(const auto& m:reader.Members()) {
            const auto r=reader.Read(m);
            if(!r)return Refuse(r.error);
            if(mode=="rewrite") {
                if(m.directory)writer.AddDirectory(m.name);
                else writer.Add(m.name,r.bytes);
                continue;
            }
            std::cout<<"member "<<m.name<<"\t"<<r.bytes.size()<<"\t"<<kit::Crc32(r.bytes)<<"\t";
            kit::XmlTree tree;
            if(m.name.ends_with(".xml")||m.name.ends_with(".rels")||m.name.ends_with(".opf")||m.name.ends_with(".xhtml")) {
                doc::XmlLimits xml;xml.maximumTextBytes=xml.maximumTokenBytes=1u<<30;xml.maximumNodes=1u<<30;xml.maximumAttributes=1024;
                const auto e=tree.Parse(r.bytes,xml);
                if(e==Error::none)std::cout<<kit::Crc32(kit::AsBytes(Canonical(tree.Root())));
                else std::cout<<doc::ErrorCode(e);
            }
            std::cout<<"\n";
        }
        if(mode=="list")return 0;
        const auto r=writer.Finish();
        return r?Save(argv[3],r.bytes):Refuse(r.error);
    }
    return -1;
}
}

int main(int argc,char** argv) {
    for(int i=1;i<argc;++i)if(std::string_view(argv[i])=="--version") {std::cout<<kit::revision<<"\n";return 0;}
    const std::map<std::string,std::function<void()>> groups={
        {"crc",CrcTests},{"deflate",DeflateTests},{"inflate",InflateTests},{"writer",WriterTests},{"reader",ReaderTests},
        {"limits",LimitTests},{"determinism",DeterminismTests},{"xml",XmlTests},{"escape",EscapeTests},{"describe",DescribeTests},{"mutation",MutationTests}};
    if(argc>2)if(const auto status=Mode(argc,argv);status>=0)return status;
    if(argc>1) {
        const auto found=groups.find(argv[1]);
        if(found==groups.end()) {std::cerr<<"unknown group "<<argv[1]<<"\n";return 2;}
        if(argc>2)mutationRounds=std::max(1L,std::atol(argv[2]));
        found->second();
    } else {
        for(const auto& [name,run]:groups)run();
    }
    if(failures) {std::cerr<<failures<<" failure(s)\n";return 1;}
    std::cout<<"ok\n";
    return 0;
}
