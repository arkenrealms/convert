// Registry-driven proof of convert_file, list_formats and identify_file. Nothing here names a
// capsule: every registered Sample goes through every conversion the registry offers it, in
// process and through the real server, so a merged format capsule is covered by existing.
// Failures name the format pair and the capsules that registered its steps.
#include "arken_file_conversion_v1/formats.hpp"
#include "arken_file_conversion_v1/audio.hpp"
#include "arken_file_conversion_v1/documents.hpp"
#include "arken_file_conversion_v1/markup.hpp"
#include "arken_file_conversion_v1/tables.hpp"
#include "arken_mcp_protocol_v1/api.hpp"
#include "arken/digest/v1/digest.hpp"
#include <algorithm>
#include <array>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
namespace fs=std::filesystem;
namespace C=arken::file_conversion::v1;
namespace R=arken::file_conversion::v1::registry;
using Json=arken::mcp::v1::Json;
using Buffer=std::vector<std::byte>;
namespace {
constexpr std::size_t samplesPerFormat=3;
constexpr double maximumCpuSeconds=20; // of one in-process sample conversion: samples are tiny
void check(bool value,const std::string& message){if(!value)throw std::runtime_error(message);}
struct Failures {
 std::vector<std::string> items;
 void add(const std::string& message){items.push_back(message);}
 void expect(bool value,const std::string& message){if(!value)add(message);}
 void finish(const char* stage) const {
  if(items.empty())return;
  std::string text=std::string(stage)+": "+std::to_string(items.size())+" failure(s)";
  for(std::size_t i=0;i<items.size()&&i<60;++i)text+="\n- "+items[i];
  if(items.size()>60)text+="\n- ...";
  throw std::runtime_error(text);
 }
};
void write(const fs::path& path,std::span<const std::byte> bytes) {
 fs::create_directories(path.parent_path());std::ofstream out(path,std::ios::binary);
 out.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));check(bool(out),"cannot write "+path.string());
}
std::optional<Buffer> read(const fs::path& path) {
 std::ifstream in(path,std::ios::binary);if(!in)return std::nullopt;
 const std::string text{std::istreambuf_iterator<char>(in),{}};const auto* begin=reinterpret_cast<const std::byte*>(text.data());
 return Buffer(begin,begin+text.size());
}
std::string digest(std::span<const std::byte> data) {
 const auto hash=arken::digest::v1::sha256(data);std::array<char,71> out{};
 check(hash&&arken::digest::v1::format_sha256(*hash,out),"digest");return {out.data(),out.size()};
}
R::Assembly assemble() {
 auto assembly=R::Assemble(R::FormatCapsules());check(bool(assembly),assembly.errorText());return assembly;
}
// Which contributions registered the steps that can read `from` and write `to`.
std::string owners(const R::Assembly& a,std::string_view from,std::string_view to) {
 std::set<std::string> names;const auto& r=a.registry;
 for(std::size_t i=0;i<r.decoders().size();++i)if(r.decoders()[i].format==from)names.insert("reader "+a.decoderOwners[i]);
 for(std::size_t i=0;i<r.encoders().size();++i)if(r.encoders()[i].format==to)names.insert("writer "+a.encoderOwners[i]);
 for(std::size_t i=0;i<r.transcoders().size();++i)if(r.transcoders()[i].from==from&&r.transcoders()[i].to==to)names.insert("transcoder "+a.transcoderOwners[i]);
 std::string text;for(const auto& name:names)text+=(text.empty()?"":", ")+name;
 return text;
}
// An extension that infers this format, or empty when other formats claim all of them.
std::string inferred(const R::Registry& r,const R::FormatInfo& f) {
 for(const auto& extension:f.extensions)if(r.formatForFileName("x."+extension)==&f)return extension;
 return {};
}
bool lossy(const R::Registry::Conversion& c) {
 return c.lossy||std::ranges::any_of(c.report,[](const auto& e){return e.first=="lossy_output"&&e.second=="true";});
}

void prepare(const fs::path& root) {
 check(!fs::exists(root),"fresh proof root required");fs::create_directories(root/"files/inputs");fs::create_directory(root/"files/outputs");
 fs::create_directory(root/"expected");fs::create_directory(root/"outside");
 const auto assembly=assemble();const auto& r=assembly.registry;Failures failures;std::string notes;
 std::ofstream requests(root/"requests.jsonl");Json expected=Json::array();std::size_t conversions=0;
 const auto send=[&](Json request,std::string kind,std::string label,Json data=Json::object()) {
  request["jsonrpc"]="2.0";request["id"]=expected.size();requests<<request.dump()<<'\n';
  expected.push_back({{"kind",kind},{"label",label},{"data",std::move(data)}});
 };
 const auto call=[&](const char* name,Json arguments,std::string kind,std::string label,Json data=Json::object()) {
  send({{"method","tools/call"},{"params",{{"name",name},{"arguments",std::move(arguments)}}}},std::move(kind),std::move(label),std::move(data));
 };
 const auto rejected=[&](Json arguments,std::string label,std::string reason,std::string code="conversionFailed") {
  call("convert_file",std::move(arguments),"toolError",std::move(label),{{"reason",reason},{"code",code}});
 };
 // Runs one conversion in process, naming it first so that a crash or a kill can be attributed.
 const auto convert=[&](const std::string& from,const std::string& to,std::span<const std::byte> bytes,const R::Options& options,const std::string& label) {
  std::ofstream(root/"progress.txt")<<label<<'\n';
  const auto start=std::clock();
  auto result=r.convert(from,to,bytes,options,R::FamilyLimits(r.format(from)->family));
  const double seconds=double(std::clock()-start)/CLOCKS_PER_SEC;
  if(seconds>1)notes+="slow ("+std::to_string(seconds)+" s): "+label+"\n";
  failures.expect(seconds<=maximumCpuSeconds,label+": a sample conversion took "+std::to_string(seconds)+" CPU seconds; samples must be tiny");
  return result;
 };
 const auto converted=[&](Json arguments,const std::string& from,const std::string& to,const R::Registry::Conversion& reference,const std::string& label) {
  const auto name=std::to_string(conversions++);write(root/"expected"/name,reference.bytes);
  // The fields convert_file adds to the report of the conversion, from the names in the request.
  const auto source=arguments.at("source_path").get<std::string>(),output=arguments.at("output_path").get<std::string>();
  const auto* named=arguments.contains("input_format")?nullptr:r.formatForFileName(source);const auto* suggested=r.formatForFileName(output);
  Json added{{"input_format_source",arguments.contains("input_format")?"argument":named&&named->id==from?"name":"content"}};
  if(named&&named->id!=from)added["name_format"]=named->id;
  if(suggested&&std::ranges::none_of(r.format(to)->extensions,[&](const auto& e){return output.ends_with("."+e);}))added["output_extension_format"]=suggested->id;
  call("convert_file",arguments,"converted",label,{{"expected",name},{"output",arguments.at("output_path")},{"input_format",from},{"output_format",to},
   {"media_type",r.format(to)->mediaType},{"route",reference.route},{"lossy",lossy(reference)},{"report_entries",reference.report.size()},{"added",added}});
 };
 send({{"method","initialize"},{"params",{{"protocolVersion","2025-11-25"},{"capabilities",Json::object()},{"clientInfo",{{"name","convert-format-proof"},{"version","1"}}}}}},"any","initialize");
 call("list_formats",Json::object(),"listing","list_formats",{{"family",""}});
 std::set<std::string> families;for(const auto& f:r.formats())families.insert(f.family);
 for(const auto& family:families)call("list_formats",{{"family",family}},"listing","list_formats family="+family,{{"family",family}});

 // Every sample, every target.
 struct Pair {std::string from,to,input;std::size_t sample;};
 std::vector<Pair> pairs;std::map<std::string,std::size_t> seen;
 for(std::size_t i=0;i<r.samples().size();++i) {
  const auto& sample=r.samples()[i];const auto& info=*r.format(sample.format);
  const auto index=seen[sample.format]++;if(index>=samplesPerFormat)continue;
  const auto who=assembly.sampleOwners[i]+" sample '"+sample.name+"' ("+sample.format+")";
  const auto input="inputs/"+sample.format+"-"+std::to_string(index)+"."+info.extensions.front();
  write(root/"files"/input,sample.bytes);
  bool readable=false,any=false;std::string first;
  for(const auto& target:r.formats()) {
   if(!r.canConvert(sample.format,target.id))continue;
   readable=true;
   const auto label=who+" to "+target.id+" ["+owners(assembly,sample.format,target.id)+"]";
   const auto result=convert(sample.format,target.id,sample.bytes,{},label);
   if(!result){if(first.empty())first=target.id+": "+result.failure->message+" ("+result.failure->code+")";continue;}
   // Hidden state shows here; the comparison with the server catches the rest.
   if(index==0)failures.expect(convert(sample.format,target.id,sample.bytes,{},label+" (again)").bytes==result.bytes,label+": converting twice gives different bytes");
   any=true;if(index==0)pairs.push_back({sample.format,target.id,input,i});
   converted({{"source_path",input},{"output_path","outputs/"+sample.format+"-"+std::to_string(index)+"-to-"+target.id},
    {"input_format",sample.format},{"output_format",target.id}},sample.format,target.id,result,label);
  }
  // A sample is a valid source: one of its readers must accept it.
  bool hasDecoder=false,decodes=false;
  for(const auto& decoder:r.decoders())if(decoder.format==sample.format&&!decodes) {
   hasDecoder=true;try{decodes=bool(decoder.run(sample.bytes,{},R::FamilyLimits(info.family)));}catch(...){decodes=false;}
  }
  failures.expect(any||decodes||(!hasDecoder&&!readable),who+": no reader accepts it; "+first);
  if(readable&&!any)notes+=who+" converts to nothing; "+first+"\n";
  // Content identification, as the server will do it.
  const auto matches=R::SniffFormats(r,sample.bytes);const auto* named=r.formatForFileName(input);
  if(info.sniff&&std::ranges::find(matches,sample.format)==matches.end())notes+=who+" is not matched by its own sniffer\n";
  call("identify_file",{{"source_path",input}},"identified","identify "+who,{{"content",matches},{"name",named?named->id:std::string()},
   {"size",sample.bytes.size()},{"sha256",digest(sample.bytes)}});
  if(index==0&&!pairs.empty()&&pairs.back().sample==i) {
   const auto to=pairs.back().to;const auto bare="inputs/"+sample.format+"-without-extension";write(root/"files"/bare,sample.bytes);
   const Json arguments{{"source_path",bare},{"output_path","outputs/sniffed-"+sample.format},{"output_format",to}};
   const auto label="content-identified "+who+" to "+to;
   if(matches.empty())rejected(arguments,label,"(unknown_input_format)");
   else if(matches.size()>1)rejected(arguments,label,"(ambiguous_input_format)");
   else if(matches.front()==sample.format)converted(arguments,sample.format,to,convert(sample.format,to,sample.bytes,{},label),label);
   else notes+=who+" has the content signature of "+matches.front()+" only\n";
  }
 }
 // Formats taken from the file names.
 std::set<std::string> inferredFrom;
 for(const auto& pair:pairs) {
  if(inferredFrom.contains(pair.from))continue;
  const auto from=inferred(r,*r.format(pair.from)),to=inferred(r,*r.format(pair.to));
  if(from.empty()||to.empty())continue;
  inferredFrom.insert(pair.from);
  const auto& bytes=r.samples()[pair.sample].bytes;const auto input="inputs/inferred-"+pair.from+"."+from;write(root/"files"/input,bytes);
  if(const auto matches=R::SniffFormats(r,bytes);matches.size()==1&&matches.front()!=pair.from) {
   notes+="content of "+pair.from+" named ."+from+" is taken for "+matches.front()+"\n";continue;
  }
  const auto label="name-inferred "+pair.from+" to "+pair.to;
  converted({{"source_path",input},{"output_path","outputs/inferred-"+pair.from+"."+to}},pair.from,pair.to,convert(pair.from,pair.to,bytes,{},label),label);
 }
 for(const auto& f:r.formats())for(const auto& extension:f.extensions)
  if(const auto* winner=r.formatForFileName("x."+extension);winner!=&f)notes+="extension ."+extension+" of "+f.id+" infers "+winner->id+"\n";
 // Every declared option once per plain value, on the first sample conversion that accepts it.
 std::size_t optioned=0;
 const auto exercise=[&](const std::vector<R::OptionSpec>& specs,const std::string& owner,const auto& applies) {
  for(const auto& spec:specs) {
   std::vector<std::string> values;const auto range=spec.type.find("..");
   if(spec.type=="boolean")values={"true","false"};
   else if(spec.type.starts_with("integer:")&&range!=std::string::npos)values={spec.type.substr(8,range-8),spec.defaultValue};
   else if(spec.type.starts_with("choice:"))for(std::size_t at=7;at<=spec.type.size();){const auto end=std::min(spec.type.find('|',at),spec.type.size());values.push_back(spec.type.substr(at,end-at));at=end+1;}
   for(const auto& value:values) {
    if(value.empty())continue;
    R::Options options;options.set(spec.name,value);std::size_t attempts=0;
    for(const auto& pair:pairs) {
     if(!applies(pair)||attempts++>=4)continue;
     const auto label=owner+" option "+spec.name+"="+value+" on "+pair.from+" to "+pair.to;
     const auto result=convert(pair.from,pair.to,r.samples()[pair.sample].bytes,options,label);
     if(!result)continue;
     const bool scalar=spec.type=="boolean"||spec.type.starts_with("integer:");
     converted({{"source_path",pair.input},{"output_path","outputs/option-"+std::to_string(optioned++)},{"input_format",pair.from},{"output_format",pair.to},
      {"options",scalar?"{\""+spec.name+"\":"+value+"}":Json{{spec.name,value}}.dump()}},pair.from,pair.to,result,label);
     break;
    }
   }
  }
 };
 const auto reads=[&](const Pair& p,const std::string& model){return std::ranges::any_of(r.decoders(),[&](const auto& d){return d.format==p.from&&d.model==model;});};
 const auto writes=[&](const Pair& p,const std::string& model){return std::ranges::any_of(r.encoders(),[&](const auto& e){return e.format==p.to&&e.model==model;});};
 for(std::size_t i=0;i<r.decoders().size();++i){const auto& d=r.decoders()[i];exercise(d.options,assembly.decoderOwners[i],[&](const Pair& p){return p.from==d.format;});}
 for(std::size_t i=0;i<r.encoders().size();++i){const auto& e=r.encoders()[i];exercise(e.options,assembly.encoderOwners[i],[&](const Pair& p){return p.to==e.format;});}
 for(std::size_t i=0;i<r.transcoders().size();++i){const auto& t=r.transcoders()[i];exercise(t.options,assembly.transcoderOwners[i],[&](const Pair& p){return p.from==t.from&&p.to==t.to;});}
 for(std::size_t i=0;i<r.transforms().size();++i){const auto& t=r.transforms()[i];exercise(t.options,assembly.transformOwners[i],[&](const Pair& p){return reads(p,t.from)&&writes(p,t.to);});}
 for(std::size_t i=0;i<r.filters().size();++i){const auto& f=r.filters()[i];exercise(f.options,assembly.filterOwners[i],[&](const Pair& p){return reads(p,f.model)&&writes(p,f.model);});}

 // Names that contradict the content, or the output format.
 const auto sampleOf=[&](std::string_view id)->const Buffer& {for(const auto& s:r.samples())if(s.format==id)return s.bytes;throw std::runtime_error("no sample of "+std::string(id));};
 const auto& png=sampleOf("png");
 for(const char* name:{"inputs/really-png.jpg","inputs/really-png.csv","inputs/right.png"})write(root/"files"/name,png);
 const auto bmp=convert("png","bmp",png,{},"png to bmp under other names");check(bool(bmp),"png sample to bmp");
 converted({{"source_path","inputs/really-png.jpg"},{"output_path","outputs/content-wins.bmp"}},"png","bmp",bmp,"a PNG named .jpg");
 converted({{"source_path","inputs/right.png"},{"output_path","outputs/name-agrees.bmp"}},"png","bmp",bmp,"a PNG named .png");
 converted({{"source_path","inputs/really-png.jpg"},{"output_path","outputs/argument.bmp"},{"input_format","png"}},"png","bmp",bmp,"a PNG named .jpg with input_format");
 converted({{"source_path","inputs/right.png"},{"output_path","outputs/other-extension.jpg"},{"output_format","bmp"}},"png","bmp",bmp,"BMP written to a .jpg name");
 rejected({{"source_path","inputs/right.png"},{"output_path","outputs/c1.bmp"},{"input_format","jpeg"}},"an explicit wrong input_format is obeyed","The content looks like png, not jpeg. (");
 rejected({{"source_path","inputs/really-png.csv"},{"output_path","outputs/c2.tsv"}},"content without a conversion","The content is png although the file name suggests csv. (conversion_unavailable)");
 write(root/"files/inputs/text.png",std::as_bytes(std::span("plain text",10)));
 rejected({{"source_path","inputs/text.png"},{"output_path","outputs/c3.bmp"}},"a text file named .png","The content has no png signature and matches no other registered format. (");
 auto both=png;for(const char c:std::string_view("TRUEVISION-XFILE.\0",18))both.push_back(std::byte(c));
 write(root/"files/inputs/two-signatures.bmp",both);
 rejected({{"source_path","inputs/two-signatures.bmp"},{"output_path","outputs/c5.png"}},"several signatures leave the name in charge","The content looks like png, tga, not bmp. (");
 auto large=png;large.resize(R::FamilyLimits("image").maximumSourceBytes+1);write(root/"files/inputs/large.png",large);
 rejected({{"source_path","inputs/large.png"},{"output_path","outputs/c4.bmp"}},"an image above its family limit","no larger than 8 MiB.","RangeError");

 // Rejections: nothing below may create a file.
 check(!pairs.empty(),"no sample converts to anything");
 const auto& any=pairs.front();const auto base=[&](const char* output){return Json{{"source_path",any.input},{"output_path",std::string("outputs/")+output},{"input_format",any.from},{"output_format",any.to}};};
 const auto with=[&](const char* output,const char* key,const char* value){auto arguments=base(output);arguments[key]=value;return arguments;};
 rejected(with("r1","options","{\"option_nobody_declares\":1}"),"undeclared option","Option 'option_nobody_declares' is not accepted by this conversion. (invalid_options)");
 for(const char* options:{"[1]","1","","{","{\"a\":null}","{\"a\":[1]}","{\"a\":{\"b\":1}}","{\"a\":1,\"a\":2}"})
  rejected(with("r2","options",options),std::string("options ")+options,"(invalid_options)");
 rejected(with("r3","input_format","no_such_format"),"unknown input format","(unknown_input_format)");
 rejected(with("r4","output_format","no_such_format"),"unknown output format","(unknown_output_format)");
 rejected(with("r5","output_format",""),"empty output format","(unknown_output_format)");
 rejected({{"source_path",any.input},{"output_path","outputs/r6.no_such_extension"}},"unknown output extension","(unknown_output_format)");
 write(root/"files/inputs/unidentified",std::as_bytes(std::span("\x01\x02\x03 no signature",17)));
 rejected({{"source_path","inputs/unidentified"},{"output_path","outputs/r7"},{"output_format",any.to}},"unidentified content","(unknown_input_format)");
 for(const auto& from:r.formats()) {
  const auto none=std::ranges::find_if(r.formats(),[&](const auto& to){return !r.canConvert(from.id,to.id);});
  if(none==r.formats().end())continue;
  auto arguments=base("r8");arguments["input_format"]=from.id;arguments["output_format"]=none->id;
  rejected(arguments,"unavailable "+from.id+" to "+none->id,"(conversion_unavailable)");break;
 }
 // The typed tools' file policy: same reader, same exclusive create.
 write(root/"outside/private.bin",r.samples()[any.sample].bytes);fs::create_symlink(root/"outside/private.bin",root/"files/escape.bin");
 fs::create_directory_symlink(root/"outside",root/"files/link");
 for(const char* source:{"../outside/private.bin","/etc/passwd","escape.bin","link/private.bin","inputs","missing.bin"}) {
  auto arguments=base("r9");arguments["source_path"]=source;call("convert_file",arguments,"refused",std::string("source ")+source);
  call("identify_file",{{"source_path",source}},"refused",std::string("identify ")+source);
 }
 for(const auto& output:{std::string("../outside/out"),std::string("/tmp/arken-unselected"),std::string("link/out"),std::string("missing/out"),std::string("outputs/")+any.from+"-0-to-"+any.to}) {
  auto arguments=base("");arguments["output_path"]=output;call("convert_file",arguments,"refused","output "+output);
 }
 auto same=base("");same["output_path"]=any.input;call("convert_file",same,"rpcError","output equals source");
 call("convert_file",{{"source_path",any.input}},"rpcError","missing output_path");
 auto extra=base("r10");extra["jpeg_quality"]=80;call("convert_file",extra,"rpcError","option outside options");
 call("list_formats",{{"unknown",1}},"rpcError","list_formats with an unknown argument");
 call("list_formats",{{"family","no_such_family"}},"toolError","unknown family",{{"reason","(unknown_family)"},{"code","conversionFailed"}});
 std::ofstream(root/"expected.json")<<Json{{"conversions",conversions},{"responses",expected}}.dump()<<'\n';
 std::ofstream(root/"notes.txt")<<notes;check(bool(requests),"requests not written");
 fs::remove(root/"progress.txt");failures.finish("Format samples");
 std::cout<<"Prepared "<<expected.size()<<" requests for "<<r.formats().size()<<" formats\n"<<notes;
}
void verifyListing(const R::Assembly& assembly,const Json& result,const std::string& family,const std::string& label,Failures& failures) {
 const auto& r=assembly.registry;const auto listing=Json::parse(result.at("structuredContent").at("formats").get<std::string>());
 failures.expect(listing.at("revision")==R::revision&&result.at("structuredContent").at("revision")==R::revision,label+": revision");
 std::size_t count=0;
 for(const auto& f:r.formats()) {
  const auto entry=std::ranges::find_if(listing.at("formats"),[&](const auto& e){return e.at("id")==f.id;});
  if(!family.empty()&&f.family!=family){failures.expect(entry==listing.at("formats").end(),label+": lists "+f.id);continue;}
  ++count;if(entry==listing.at("formats").end()){failures.add(label+": lacks "+f.id);continue;}
  std::set<std::string> targets,models;bool reads=false,writes=false;
  for(const auto& to:r.formats())if(r.canConvert(f.id,to.id))targets.insert(to.id);
  for(const auto& d:r.decoders())if(d.format==f.id){models.insert(d.model);reads=true;}
  for(const auto& e:r.encoders())if(e.format==f.id){models.insert(e.model);writes=true;}
  for(const auto& t:r.transcoders()){reads=reads||t.from==f.id;writes=writes||t.to==f.id;}
  failures.expect(entry->at("name")==f.name&&entry->at("family")==f.family&&entry->at("extensions")==Json(f.extensions)&&entry->at("media_type")==f.mediaType
   &&entry->at("can_read")==reads&&entry->at("can_write")==writes&&entry->at("models")==Json(models)
   &&entry->value("converts_to",Json::array())==Json(targets),label+": wrong entry for "+f.id+": "+entry->dump());
 }
 failures.expect(listing.at("formats").size()==count,label+": format count");
 if(!family.empty())return;
 failures.expect(listing.at("decoders").size()==r.decoders().size()&&listing.at("encoders").size()==r.encoders().size()
  &&listing.at("transcoders").size()==r.transcoders().size()&&listing.at("filters").size()==r.filters().size(),label+": step count");
 for(std::size_t i=0;i<r.encoders().size()&&i<listing.at("encoders").size();++i) {
  const auto& e=r.encoders()[i];const auto& entry=listing.at("encoders")[i];
  failures.expect(entry.at("format")==e.format&&entry.at("notes")==e.notes&&entry.at("options").size()==e.options.size(),label+": encoder "+e.format);
 }
}
void verify(const fs::path& root) {
 const auto assembly=assemble();std::ifstream manifest(root/"expected.json");const auto plan=Json::parse(manifest);const auto& expected=plan.at("responses");
 std::ifstream actual(root/"actual.jsonl");std::string line;std::size_t index=0,conversions=0;Failures failures;
 while(std::getline(actual,line)) {
  check(index<expected.size(),"extra MCP response");const auto& test=expected.at(index);const auto label=test.at("label").get<std::string>();
  const auto response=Json::parse(line);check(response.at("id")==index,"response order changed at "+label);++index;
  const auto kind=test.at("kind").get<std::string>();const auto& data=test.at("data");
  if(kind=="rpcError"){failures.expect(response.contains("error"),label+": expected a protocol rejection");continue;}
  if(!response.contains("result")){failures.add(label+": "+response.dump());continue;}
  const auto& result=response.at("result");const bool isError=result.value("isError",false);
  if(kind=="refused"){failures.expect(isError,label+": must be refused");continue;}
  if(kind=="toolError") {
   if(!isError){failures.add(label+": expected a rejection");continue;}
   const auto detail=Json::parse(result.at("content").at(0).at("text").get<std::string>());
   failures.expect(detail.at("code")==data.at("code")&&detail.at("message").get<std::string>().find(data.at("reason").get<std::string>())!=std::string::npos,label+": "+detail.dump());
   continue;
  }
  if(isError){failures.add(label+": converts in process but not through the server: "+result.at("content").at(0).at("text").get<std::string>());continue;}
  if(kind=="listing"){verifyListing(assembly,result,data.at("family"),label,failures);continue;}
  if(kind=="any")continue;
  const auto& value=result.at("structuredContent");
  if(kind=="identified") {
   const auto name=data.at("name").get<std::string>();auto all=data.at("content");
   if(!name.empty()&&std::ranges::find(all,Json(name))==all.end())all.push_back(name);
   failures.expect(value.at("content_formats")==data.at("content")&&value.at("formats")==all&&value.value("name_format",std::string())==name
    &&value.at("source_bytes")==data.at("size")&&value.at("sha256")==data.at("sha256"),label+": "+value.dump());
   continue;
  }
  ++conversions;
  const auto output=read(root/"files"/data.at("output").get<std::string>()),reference=read(root/"expected"/data.at("expected").get<std::string>());
  if(!output||!reference){failures.add(label+": output file missing");continue;}
  failures.expect(*output==*reference,label+": the server's bytes differ from the in-process conversion (not deterministic)");
  failures.expect(value.at("output_path")==data.at("output")&&value.at("output_bytes")==output->size()&&value.at("sha256")==digest(*output)&&value.at("durable")==true,label+": file metadata: "+value.dump());
  auto report=Json::parse(value.at("report").get<std::string>(),nullptr,false);Json added=Json::object();
  if(report.is_object())for(const char* field:{"input_format_source","name_format","output_extension_format"})
   if(report.contains(field)){added[field]=report.at(field);report.erase(field);}
  failures.expect(added==data.at("added"),label+": report says "+added.dump()+", expected "+data.at("added").dump());
  failures.expect(report.is_object()&&report.empty()==(data.at("report_entries")==0),label+": report is not the JSON object of the conversion report");
  for(const char* field:{"input_format","output_format","media_type","route","lossy"})
   failures.expect(value.at(field)==data.at(field),label+": "+field+" is "+value.at(field).dump()+", expected "+data.at(field).dump());
 }
 if(index<expected.size())failures.add("no response to: "+expected.at(index).at("label").get<std::string>()+" (the server stopped there)");
 std::size_t outputs=0;for(const auto& entry:fs::directory_iterator(root/"files/outputs")){(void)entry;++outputs;}
 failures.expect(outputs==conversions&&(index<expected.size()||conversions==plan.at("conversions")),"a failed request created an output, or a conversion is missing");
 failures.expect(std::distance(fs::directory_iterator(root/"outside"),fs::directory_iterator{})==1,"output escaped the root");
 failures.finish("Format proof");
 std::cout<<"PASS "<<index<<" responses; "<<conversions<<" conversions between "<<assembly.registry.formats().size()<<" formats with the in-process bytes\n";
}

// ---- Composition without a server: validation, limits, options and equality with the typed owners. ----
void bad(R::Registry& r) {
 const auto info=[](std::string id,std::vector<std::string> extensions,std::string media){return R::FormatInfo{std::move(id),"X","x",std::move(extensions),std::move(media),{}};};
 r.addFormat(info("png",{"png2"},"image/png"));r.addFormat(info("noext",{},"a/b"));r.addFormat(info("emptyext",{""},"a/b"));
 r.addFormat(info("nomedia",{"nm"},""));r.addFormat(info("dotted",{".dot"},"a/b"));
 const auto encode=[](const R::Model&,const R::Options&,const R::Limits&){return R::EncodeFailure("x","x");};
 r.addDecoder({"ghost","image",{},[](R::Bytes,const R::Options&,const R::Limits&){return R::DecodeFailure("x","x");},{}});
 r.addEncoder({"phantom","image",{},encode,{}});r.addEncoder({"png","image",{},{},{}});
 r.addTranscoder({"png","spectre",{},[](R::Bytes,const R::Options&,const R::Limits&){return R::EncodeFailure("x","x");},{}});
 r.addSample({"wraith","w",{std::byte{1}}});r.addSample({"png","hollow",{}});
}
void nothing(R::Registry&) {}
void throwing(R::Registry&) {throw std::runtime_error("boom");}
void composition() {
 Failures f;
 const std::array<R::Contribution,3> broken{{{"arken_fmt_bad_v1",&bad},{"arken_fmt_nothing_v1",&nothing},{"arken_fmt_throwing_v1",&throwing}}};
 const auto rejected=R::Assemble(broken);const auto text=rejected.errorText();
 for(const char* part:{"arken_fmt_bad_v1: format 'png' is already registered by arken_file_conversion_v1","format 'noext' has no file extension","invalid extension ''",
   "'nomedia' has an empty media type","invalid extension '.dot'","decoder 'ghost' names the unregistered format 'ghost'","encoder 'phantom' names the unregistered format 'phantom'",
   "encoder 'png' has no function","transcoder 'png' to 'spectre' names the unregistered format 'spectre'","sample 'w' names the unregistered format 'wraith'","sample 'hollow' is empty",
   "arken_fmt_nothing_v1: registers nothing","arken_fmt_throwing_v1: registration failed: boom"})
  f.expect(text.find(part)!=std::string::npos,std::string("validation does not report: ")+part+"\n"+text);
 const auto assembly=assemble();
 for(const auto& capsule:R::FormatCapsules())f.expect(capsule.add!=nullptr,"null registration");

 constexpr std::uint64_t MiB=1024*1024;
 const auto limit=[&](const char* family,std::uint64_t source,std::uint64_t output){const auto& l=R::FamilyLimits(family);
  f.expect(l.maximumSourceBytes==source*MiB&&l.maximumOutputBytes==output*MiB,std::string("limits of ")+family);};
 limit("image",8,8);limit("audio",64,64);limit("document",32,32);limit("table",32,32);limit("markup",8,8);limit("subtitle",8,8);
 limit("archive",256,256);limit("font",32,32);limit("some_new_family",64,64);
 f.expect(R::FamilyLimits("archive").maximumModelBytes==512*MiB&&R::MaximumFamilySourceBytes()==256*MiB,"archive model limit");

 // Built-ins alone, so an extra decoder or encoder from a capsule cannot change the comparison.
 R::Registry r;R::RegisterBuiltInFormats(r);
 const auto sample=[&](const std::string& id)->const Buffer& {for(const auto& s:r.samples())if(s.format==id)return s.bytes;throw std::runtime_error("no sample for "+id);};
 for(const auto& info:r.formats())f.expect(!sample(info.id).empty(),"sample "+info.id);
 // Every sample converts through the typed owner, and through the registry to the same bytes.
 std::size_t compared=0;
 const auto same=[&](const std::string& from,const std::string& to,bool ok,const Buffer& bytes,const R::Options& options={}) {
  const auto result=r.convert(from,to,sample(from),options,R::FamilyLimits(r.format(from)->family));++compared;
  f.expect(ok&&result&&result.bytes==bytes,"registry and typed owner disagree: "+from+" to "+to+(result?"":": "+result.failure->message));
 };
 const auto opt=[](std::initializer_list<std::pair<std::string,std::string>> values){R::Options o;for(const auto& [k,v]:values)o.set(k,v);return o;};
 using I=C::image::Format;
 const std::pair<std::string,I> images[]={{"png",I::png},{"jpeg",I::jpeg},{"bmp",I::bmp},{"tga",I::tga},{"gif",I::gif},{"ico",I::ico},{"cur",I::ico},{"tiff",I::tiff},{"webp",I::webp},{"dds",I::dds}};
 for(const auto& [from,input]:images)for(const auto& [to,output]:images)if(to!="cur"&&C::SupportsStandaloneOutput(output)) {
  const auto typed=C::ConvertStandaloneImage(sample(from),{input,output});same(from,to,bool(typed),typed.bytes);
 }
 C::ImageOptions image{I::png,I::webp};image.webpLossless=false;image.webpQuality=60;same("png","webp",true,C::ConvertStandaloneImage(sample("png"),image).bytes,opt({{"webp_lossless","false"},{"webp_quality","60"}}));
 image={I::png,I::jpeg};image.jpegQuality=40;same("png","jpeg",true,C::ConvertStandaloneImage(sample("png"),image).bytes,opt({{"jpeg_quality","40"}}));
 image={I::png,I::tiff};image.tiffDeflate=true;same("png","tiff",true,C::ConvertStandaloneImage(sample("png"),image).bytes,opt({{"tiff_deflate","true"}}));
 using A=C::audio::Container;
 const std::pair<std::string,A> sounds[]={{"wav",A::wav},{"flac",A::flac},{"aiff",A::aiff},{"mp3",A::mp3},{"opus",A::opus},{"vorbis",A::vorbis}};
 for(const auto& [from,input]:sounds)for(const auto& [to,output]:sounds){const auto typed=C::ConvertStandaloneAudio(input,output,sample(from));same(from,to,bool(typed),typed.bytes);}
 C::audio::LossyOptions vbr;vbr.mp3RateControl=C::audio::Mp3RateControl::vbr;vbr.mp3VbrQuality=5;
 same("wav","mp3",true,C::ConvertStandaloneAudio(A::wav,A::mp3,sample("wav"),vbr).bytes,opt({{"mp3_rate_control","vbr"},{"mp3_vbr_quality","5"}}));
 const std::pair<std::string,C::DocumentInput> documents[]={{"docx",C::DocumentInput::docx},{"rtf",C::DocumentInput::rtf},{"pptx",C::DocumentInput::pptx},{"odt",C::DocumentInput::odt},{"odp",C::DocumentInput::odp},{"epub",C::DocumentInput::epub}};
 for(const auto& [from,input]:documents)for(const bool markdown:{false,true}) {
  const auto typed=C::ConvertStandaloneDocument({input,markdown?C::document::OutputFormat::markdown:C::document::OutputFormat::text,false},sample(from));
  same(from,markdown?"markdown":"txt",bool(typed),typed.bytes);
 }
 using T=C::tabular::TableFormat;
 const std::pair<std::string,T> tables[]={{"csv",T::csv},{"tsv",T::tsv},{"json",T::json},{"xlsx",T::xlsx},{"ods",T::ods}};
 for(const auto& [from,input]:tables)for(const auto& [to,output]:tables)if(from!=to&&(output==T::csv||output==T::tsv||output==T::json)) {
  C::TableOptions table;table.input=input;table.output=output;const auto typed=C::ConvertStandaloneTable(table,sample(from));same(from,to,bool(typed),typed.bytes);
 }
 C::TableOptions table;table.input=T::xlsx;table.output=T::json;table.json=C::tabular::JsonShape::objects;table.sheet={C::tabular::SheetSelection::name,0,"Data"};
 same("xlsx","json",true,C::ConvertStandaloneTable(table,sample("xlsx")).bytes,opt({{"json_shape","objects"},{"sheet_name","Data"}}));
 table={};table.input=T::json;table.output=T::csv;table.delimiter=';';same("json","csv",true,C::ConvertStandaloneTable(table,sample("json")).bytes,opt({{"delimiter","semicolon"}}));
 using M=C::markup::Format;
 for(const auto& [from,to,input,output]:{std::tuple{"html","markdown",M::html,M::markdown},{"markdown","html",M::markdown,M::html},{"srt","vtt",M::srt,M::vtt},{"vtt","srt",M::vtt,M::srt}}) {
  C::MarkupOptions markup;markup.input=input;markup.output=output;const auto typed=C::ConvertStandaloneMarkup(markup,sample(from));same(from,to,bool(typed),typed.bytes);
 }
 // Option validation of the typed tools.
 const auto refuses=[&](const std::string& from,const std::string& to,std::initializer_list<std::pair<std::string,std::string>> values) {
  const auto result=r.convert(from,to,sample(from),opt(values),R::FamilyLimits(r.format(from)->family));
  f.expect(!result&&result.failure->code=="invalid_options",from+" to "+to+" accepts "+values.begin()->first+"="+values.begin()->second);
 };
 refuses("png","jpeg",{{"jpeg_quality","0"}});refuses("png","jpeg",{{"jpeg_quality","1.5"}});refuses("png","jpeg",{{"alpha_policy","drop"}});refuses("png","jpeg",{{"webp_quality","5"}});
 refuses("png","webp",{{"webp_quality","80"}});refuses("png","webp",{{"webp_quality","80"},{"webp_lossless","true"}});refuses("png","webp",{{"webp_lossless","1"}});refuses("png","tiff",{{"tiff_deflate","yes"}});
 refuses("wav","mp3",{{"mp3_vbr_quality","2"}});refuses("wav","mp3",{{"mp3_bitrate_kbps","128"},{"mp3_rate_control","vbr"}});refuses("wav","mp3",{{"mp3_rate_control","abr"}});
 refuses("wav","opus",{{"opus_bitrate_kbps","5"}});refuses("wav","vorbis",{{"vorbis_quality","101"}});refuses("wav","flac",{{"vorbis_quality","50"}});
 refuses("docx","txt",{{"include_notes","true"}});refuses("pptx","txt",{{"include_notes","1"}});
 refuses("csv","json",{{"delimiter","pipe"}});refuses("csv","json",{{"sheet_index","0"}});refuses("xlsx","csv",{{"sheet_index","0"},{"sheet_name","Data"}});refuses("xlsx","csv",{{"sheet_name",""}});
 refuses("html","markdown",{{"full_document","true"}});refuses("markdown","html",{{"full_document","1"}});
 for(const char* absent:{"heif","heic","avif"})f.expect(!r.format(absent),"HEIF/AVIF must not be admitted by the built-ins");
 for(const auto& s:r.samples())if(const auto found=R::SniffFormats(r,s.bytes);r.format(s.format)->sniff&&s.format!="tga")
  f.expect(found==std::vector<std::string>{s.format},"built-in signatures do not identify the "+s.format+" sample alone");

 // A route that accepts the options reports ahead of one that does not declare them.
 r.addDecoder({"txt","second",{{"depth","integer:1..9","1","x"}},[](R::Bytes,const R::Options&,const R::Limits&){return R::DecodeFailure("deep","Deep failure.");},{}});
 r.addDecoder({"txt","first",{},[](R::Bytes,const R::Options&,const R::Limits&){return R::DecodeFailure("shallow","Shallow failure.");},{}});
 const auto never=[](const R::Model&,const R::Options&,const R::Limits&){return R::EncodeFailure("never","Never.");};
 r.addEncoder({"cur","first",{},never,{}});r.addEncoder({"cur","second",{},never,{}});
 const auto deep=opt({{"depth","2"}}),other=opt({{"other","2"}});
 f.expect(r.convert("txt","cur",sample("txt"),deep).failure->code=="deep"&&r.convert("txt","cur",sample("txt")).failure->code=="deep"
  &&r.convert("txt","cur",sample("txt"),other).failure->code=="invalid_options","failure selection among routes");
 // A step that returns another model kind than it declares never reaches the next step.
 R::Registry t;const auto plain=[&](const char* id){t.addFormat({id,id,"x",{id},"a/b",{}});};plain("in");plain("out");plain("far");bool encoderRan=false;
 t.addDecoder({"in","text",{{"empty","boolean","false","x"}},[](R::Bytes,const R::Options& o,const R::Limits&){R::Decoded d;if(o.has("empty"))d.model.kind="text";else d.model=R::MakeModel("number",7);return d;},{}});
 const auto ran=[&](const R::Model&,const R::Options&,const R::Limits&){encoderRan=true;return R::Encoded{std::nullopt,{std::byte{1}},{}};};
 t.addEncoder({"out","text",{},ran,{}});
 t.addDecoder({"far","text",{},[](R::Bytes,const R::Options&,const R::Limits&){R::Decoded d;d.model=R::MakeModel("text",std::string("x"));return d;},{}});
 t.addFilter({"text",{{"swap","boolean","false","x"}},[](const R::Model&,const R::Options&,const R::Limits&){R::Decoded d;d.model=R::MakeModel("number",7);return d;},{}});
 t.addTransform({"text","other",{},[](const R::Model&,const R::Options&,const R::Limits&){R::Decoded d;d.model=R::MakeModel("number",7);return d;},{}});
 t.addEncoder({"in","other",{},ran,{}});
 const std::array<std::byte,1> one{std::byte{1}};
 for(const auto& [from,to,options]:{std::tuple{"in","out",opt({})},{"in","out",opt({{"empty","true"}})},{"far","out",opt({{"swap","true"}})},{"far","in",opt({})}}) {
  const auto result=t.convert(from,to,one,options);f.expect(!result&&result.failure->code=="internal_failure"&&!encoderRan,std::string("a mistyped model reaches the encoder: ")+from+" to "+to);
 }
 f.expect(bool(t.convert("far","out",one)),"a correctly typed model converts");
 // Sniffers on every short prefix, suffix and byte flip of every sample, in buffers of the exact size
 // (a sanitizer build reports any read past them); SniffFormats would hide an exception.
 const auto sniffs=[&](const Buffer& bytes) {
  const Buffer exact(bytes);
  for(const auto& info:assembly.registry.formats())if(info.sniff)
   try{(void)info.sniff(exact);}catch(...){f.add("the "+info.id+" sniffer throws on "+std::to_string(exact.size())+" bytes");}
 };
 for(const auto& s:assembly.registry.samples()) {
  for(std::size_t n=0;n<=s.bytes.size()&&n<=64;++n){sniffs({s.bytes.begin(),s.bytes.begin()+std::ptrdiff_t(n)});sniffs({s.bytes.end()-std::ptrdiff_t(n),s.bytes.end()});}
  if(s.bytes.size()>65536)continue;
  const auto tail=s.bytes.size()>64?s.bytes.size()-64:0;
  for(std::size_t i=0;i<s.bytes.size();++i)if(i<64||i>=tail){auto changed=s.bytes;changed[i]=std::byte{0xFF};sniffs(changed);}
 }
 f.finish("Format registry");
 std::cout<<"PASS registry of "<<assembly.registry.formats().size()<<" formats from "<<R::FormatCapsules().size()<<" capsules plus built-ins; "<<compared<<" conversions equal the typed owners\n";
}
}
int main(int argc,char** argv) {
 for(int i=1;i<argc;++i)if(std::string_view(argv[i])=="--version"){std::cout<<"arken-convert-format-tests-r1\n";return 0;}
 try {
  const std::string_view mode=argc>1?argv[1]:"";
  if(argc==2&&mode=="--composition")composition();
  else if(argc==3&&mode=="--prepare")prepare(argv[2]);
  else if(argc==3&&mode=="--verify")verify(argv[2]);
  else throw std::runtime_error("expected --composition, or --prepare/--verify and a proof path");
  return 0;
 }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
