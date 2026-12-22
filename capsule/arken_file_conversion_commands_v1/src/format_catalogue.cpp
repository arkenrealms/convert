#include "format_catalogue.hpp"
#include <algorithm>
#include <charconv>
#include <set>

namespace arken::file_conversion::commands::v1 {
namespace R=registry;
const R::Assembly& formatAssembly() {
 static const auto value=R::Assemble(R::FormatCapsules());return value;
}
namespace {
Json optionsJson(const std::vector<R::OptionSpec>& specs) {
 Json result=Json::array();
 for(const auto& s:specs)result.push_back({{"name",s.name},{"type",s.type},{"default",s.defaultValue},{"description",s.description}});
 return result;
}
struct Capability {std::set<std::string> reads,writes;std::vector<std::string> targets;bool canRead=false,canWrite=false;};
Capability capability(const R::Registry& r,const std::string& id) {
 Capability c;
 for(const auto& d:r.decoders())if(d.format==id)c.reads.insert(d.model);
 for(const auto& e:r.encoders())if(e.format==id)c.writes.insert(e.model);
 c.canRead=!c.reads.empty();c.canWrite=!c.writes.empty();
 for(const auto& t:r.transcoders()){c.canRead=c.canRead||t.from==id;c.canWrite=c.canWrite||t.to==id;}
 for(const auto& f:r.formats())if(r.canConvert(id,f.id))c.targets.push_back(f.id);
 std::ranges::sort(c.targets);
 return c;
}
std::vector<const R::FormatInfo*> sorted(const R::Registry& r) {
 std::vector<const R::FormatInfo*> result;
 for(const auto& f:r.formats())result.push_back(&f);
 std::ranges::stable_sort(result,[](const auto* a,const auto* b){return std::tie(a->family,a->id)<std::tie(b->family,b->id);});
 return result;
}
std::string cell(std::string_view text) {
 std::string result;
 for(const char c:text){if(c=='|')result+="\\|";else if(c=='\n'||c=='\r')result+=' ';else result+=c;}
 return result;
}
// Counts and flags the built-in formats report (Number and Flag in formats.cpp), except those the
// suffixes in scalarName already cover. Sorted.
constexpr std::string_view scalarNames[]={
 "alpha_flattened","bits_per_sample","block_quotes","byte_order_mark","channels","chapters","code_blocks","columns","comments_skipped","cues",
 "dropped_blocks","dropped_cue_settings","dropped_elements","dropped_identifiers","encoder_delay_trimmed","encoder_delay_unknown",
 "excluded_annotations","excluded_deletions","excluded_graphics","excluded_images","excluded_navigation","excluded_non_linear","excluded_notes",
 "excluded_placeholders","excluded_scripts","excluded_unsupported_items","formulas","formulas_without_value","frames","headings","height",
 "html_escaped","images","images_as_text","links","links_as_text","list_items","lossy_output","lossy_source","merged_ranges","missing_indices",
 "notes_included","original_sample_rate","paragraphs","ragged_rows","renamed_keys","rows","sample_rate","selected_sheet","silenced_frames",
 "skipped_metadata","slides","source_bits_per_channel","source_frames","streams_skipped","stripped_tags","table_rows","tables","tables_as_paragraphs",
 "tags_skipped","thematic_breaks","toc_headings","trimmed_leading_frames","trimmed_repeated_cells","trimmed_repeated_rows","trimmed_trailing_frames",
 "unknown_entities","unsafe_images","unsafe_links","width"};
bool scalarName(std::string_view name) {
 return name.ends_with("_dropped")||name.ends_with("_count")||std::ranges::binary_search(scalarNames,name);
}
std::string code(std::string_view text){return text.empty()?std::string():"`"+cell(text)+"`";}
template<class Range> std::string codes(const Range& values,std::string_view separator=", ") {
 std::string result;
 for(const auto& value:values){if(!result.empty())result+=separator;result+=code(value);}
 return result;
}
}
Json formatListing(const R::Assembly& assembly,std::string_view family) {
 const auto& r=assembly.registry;
 std::set<std::string> ids,models;
 Json formats=Json::array(),decoders=Json::array(),encoders=Json::array(),transforms=Json::array(),transcoders=Json::array(),filters=Json::array();
 for(const auto* f:sorted(r)) {
  if(!family.empty()&&f->family!=family)continue;
  ids.insert(f->id);const auto c=capability(r,f->id);
  models.insert(c.reads.begin(),c.reads.end());models.insert(c.writes.begin(),c.writes.end());
  std::set<std::string> all=c.reads;all.insert(c.writes.begin(),c.writes.end());
  Json entry{{"id",f->id},{"name",f->name},{"family",f->family},{"extensions",f->extensions},{"media_type",f->mediaType},
   {"can_read",c.canRead},{"can_write",c.canWrite},{"models",all},{"maximum_source_bytes",R::FamilyLimits(f->family).maximumSourceBytes}};
  if(c.canRead)entry["converts_to"]=c.targets;
  formats.push_back(std::move(entry));
 }
 // A transform reaches one more model, whose filters and encoders then apply as well.
 for(const auto& t:r.transforms())if(models.contains(t.from)||models.contains(t.to))
  transforms.push_back({{"from",t.from},{"to",t.to},{"options",optionsJson(t.options)},{"notes",t.notes}});
 for(const auto& d:r.decoders())if(ids.contains(d.format))
  decoders.push_back({{"format",d.format},{"model",d.model},{"options",optionsJson(d.options)},{"notes",d.notes}});
 for(const auto& e:r.encoders())if(ids.contains(e.format))
  encoders.push_back({{"format",e.format},{"model",e.model},{"options",optionsJson(e.options)},{"notes",e.notes},{"lossy",e.lossy}});
 for(const auto& t:r.transcoders())if(ids.contains(t.from)||ids.contains(t.to))
  transcoders.push_back({{"from",t.from},{"to",t.to},{"options",optionsJson(t.options)},{"notes",t.notes},{"lossy",t.lossy}});
 for(const auto& f:r.filters())if(models.contains(f.model))
  filters.push_back({{"model",f.model},{"options",optionsJson(f.options)},{"notes",f.notes},{"lossy",f.lossy}});
 return {{"revision",R::revision},{"formats",formats},{"decoders",decoders},{"encoders",encoders},{"transforms",transforms},
  {"transcoders",transcoders},{"filters",filters}};
}
std::string formatMarkdown(const R::Assembly& assembly) {
 const auto& r=assembly.registry;const auto formats=sorted(r);
 std::string rows,matrix;std::size_t readable=0,writable=0,pairs=0;std::string family;
 for(const auto* f:formats) {
  const auto c=capability(r,f->id);readable+=c.canRead;writable+=c.canWrite;pairs+=c.targets.size();
  if(f->family!=family){family=f->family;
   rows+="\n### "+cell(family)+"\n\nMaximum source: "+std::to_string(R::FamilyLimits(family).maximumSourceBytes/(1024*1024))
    +" MiB.\n\n| Format | Name | Extensions | Media type | Read | Write |\n| --- | --- | --- | --- | --- | --- |\n";}
  rows+="| "+code(f->id)+" | "+cell(f->name)+" | "+codes(f->extensions)+" | "+code(f->mediaType)+" | "+(c.canRead?"yes":"no")+" | "+(c.canWrite?"yes":"no")+" |\n";
  if(c.canRead)matrix+="| "+code(f->id)+" | "+codes(c.targets)+" |\n";
 }
 // Steps sorted by label, so that a merged capsule adds lines instead of moving them.
 struct Step {std::string label,notes;const std::vector<R::OptionSpec>* options;};
 std::vector<Step> steps;
 for(const auto& d:r.decoders())steps.push_back({"read "+code(d.format)+" ("+d.model+")",d.notes,&d.options});
 for(const auto& e:r.encoders())steps.push_back({"write "+code(e.format)+" ("+e.model+(e.lossy?", lossy)":")"),e.notes,&e.options});
 for(const auto& t:r.transcoders())steps.push_back({"convert "+code(t.from)+" to "+code(t.to)+(t.lossy?" (lossy)":""),t.notes,&t.options});
 for(const auto& t:r.transforms())steps.push_back({"bridge "+t.from+" to "+t.to,t.notes,&t.options});
 for(const auto& f:r.filters())steps.push_back({"process "+f.model+(f.lossy?" (lossy)":""),f.notes,&f.options});
 std::ranges::stable_sort(steps,{},&Step::label);
 std::string options,notes;
 for(const auto& s:steps) {
  for(const auto& o:*s.options)options+="| "+s.label+" | "+code(o.name)+" | "+code(o.type)+" | "+code(o.defaultValue)+" | "+cell(o.description)+" |\n";
  if(!s.notes.empty())notes+="- **"+s.label+"**: "+cell(s.notes)+"\n";
 }
 return "# Supported formats\n\n<!-- Generated by arken-convert-commands --formats-markdown; do not edit. -->\n\n"
  "Generated from the format registry (`"+std::string(R::revision)+"`): "+std::to_string(formats.size())+" formats, "+std::to_string(readable)+" readable, "
  +std::to_string(writable)+" writable, "+std::to_string(pairs)+" conversions. Every conversion below is available through the\n`convert_file` tool; `list_formats` returns the same data as JSON.\n\n"
  "## Formats by family\n"+rows+"\n## Conversions\n\n| From | To |\n| --- | --- |\n"+matrix
  +"\n## Options\n\nAn option is accepted only when a step of the selected conversion declares it. A processing step runs when one\nof its options is present.\n\n"
  "| Step | Option | Type | Default | Description |\n| --- | --- | --- | --- | --- |\n"+options+"\n## Profiles\n\n"+notes;
}
std::optional<R::Options> readOptions(std::string_view text) {
 try {
  const auto value=arken::mcp::v1::parseBoundedJson(text,arken::mcp::v1::maximumRequestBytes); // rejects duplicate names
  if(!value.is_object())return std::nullopt;
  R::Options options;
  for(const auto& [name,item]:value.items()) {
   if(item.is_string())options.set(name,item.get<std::string>());
   else if(item.is_boolean()||item.is_number())options.set(name,item.dump());
   else return std::nullopt;
  }
  return options;
 }catch(const std::exception&){return std::nullopt;}
}
std::string boundedText(std::string_view text,std::size_t maximum) {
 const bool cut=text.size()>maximum;
 if(cut){std::size_t end=maximum-3;while(end>0&&(static_cast<unsigned char>(text[end])&0xC0u)==0x80u)--end;text=text.substr(0,end);}
 // The serializer replaces invalid UTF-8; reading its string back gives the repaired text.
 auto result=Json::parse(Json(text).dump(-1,' ',false,Json::error_handler_t::replace)).get<std::string>();
 return cut?result+"...":result;
}
Json reportJson(const R::Report& report) {
 const auto scalar=[](const std::string& name,const std::string& text)->Json{
  if(!scalarName(name))return text;
  if(text=="true"||text=="false")return text=="true";
  std::int64_t number=0;const auto end=text.data()+text.size();const auto parsed=std::from_chars(text.data(),end,number);
  // Exact in every JSON client: canonical text within 2^53.
  if(parsed.ec==std::errc{}&&parsed.ptr==end&&std::to_string(number)==text&&number<=9007199254740991&&number>=-9007199254740991)return number;
  return text;
 };
 Json result=Json::object();std::set<std::string> repeated;std::size_t used=0,omitted=0;
 for(const auto& [fullName,fullText]:report) {
  const auto name=boundedText(fullName,maximumReportTextBytes),text=boundedText(fullText,maximumReportTextBytes);
  const auto size=name.size()+text.size()+8;
  if(size>maximumReportBytes-used){++omitted;continue;}
  used+=size;
  if(!result.contains(name)){result[name]=scalar(name,text);continue;}
  if(repeated.insert(name).second)result[name]=Json::array({result[name]});
  result[name].push_back(scalar(name,text));
 }
 if(omitted)result["report_truncated"]=omitted;
 return result;
}
bool lossy(const R::Registry::Conversion& conversion) {
 return conversion.lossy||std::ranges::any_of(conversion.report,[](const auto& entry){return entry.first=="lossy_output"&&entry.second=="true";});
}
}
