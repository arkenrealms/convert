#include "xml.hpp"

// .NET resources (.resx). Only string entries are read; entries with a type or mimetype
// (files, images, serialised objects) are counted and dropped.
namespace arken::fmt::l10n {
using namespace detail;
Decoded ReadResx(Bytes source, const Limits& limits) noexcept {
    using Event = XmlReader::Event;
    return GuardRead(source, limits, [&](Reading& r) {
        const auto text = XmlText(source);
        XmlReader x(text);
        while (x.child(r.counts) != Event::start) {}
        if (x.name() != "root" || !x.space().empty()) Fail("not_resx", "The XML root element is not that of a .NET resource file.");
        std::set<std::string> seen;
        std::uint64_t inner = 0;
        bool known = false;
        for (;;) {
            const auto event = x.child(r.counts);
            if (event == Event::end) break;
            if (event != Event::start) continue;
            if (x.name() == "resheader") {
                const auto* name = x.attribute("name");
                const bool mime = name && *name == "resmimetype";
                const auto value = x.content(inner);
                if (mime && Trim(value) != "text/microsoft-resx") Fail("unsupported_variant", "Only text/microsoft-resx resource files are read.");
                known = true;
                inner = 0;
                continue;
            }
            if (x.name() != "data") {
                if (x.name() == "metadata") r.counts.add("metadata_entries_dropped");
                else if (x.name() == "assembly") r.counts.add("assembly_entries_dropped");
                else if (x.name() != "schema") r.counts.add("other_elements_dropped");
                x.skip();
                continue;
            }
            known = true;
            const auto* name = x.attribute("name");
            if (!name) Fail("resx_malformed", "A data element has no name.");
            const auto* type = x.attribute("type");
            if (x.attribute("mimetype") || (type && *type != "System.String" && !type->starts_with("System.String,"))) {
                r.counts.add("non_string_entries_dropped");
                x.skip();
                continue;
            }
            Unit unit;
            unit.key = *name;
            bool value = false;
            for (;;) {
                const auto child = x.child(r.counts);
                if (child == Event::end) break;
                if (child != Event::start) continue;
                if (x.name() == "value" && !value) {
                    value = true;
                    unit.target = x.content(inner);
                } else if (x.name() == "comment") Join(unit.comment, x.content(inner), "\n");
                else {
                    r.counts.add("other_elements_dropped");
                    x.skip();
                }
            }
            if (unit.key.empty()) Fail("resx_malformed", "A data element has an empty name.");
            if (!value) r.counts.add("entries_without_value");
            if (!seen.insert(unit.key).second) r.counts.add("duplicate_keys");
            r.units.add(std::move(unit));
        }
        while (x.child(r.counts) != Event::done) {}
        if (!known) Fail("not_resx", "The XML holds no .NET resource header or entry.");
        r.counts.add("inline_tags_reduced", inner);
        r.counts.add("xml_comments_dropped", x.innerComments());
    });
}
Encoded WriteResx(const Table& table, const WriteOptions&, const Limits& limits) noexcept {
    return GuardWrite([&] {
        auto w = FromTable(table, {"key", "target"}, limits);
        DropHeaders(w);
        Out out(limits);
        // The standard schema and header block that Visual Studio and ResXResourceWriter emit.
        out << R"(<?xml version="1.0" encoding="utf-8"?>
<root>
  <xsd:schema id="root" xmlns="" xmlns:xsd="http://www.w3.org/2001/XMLSchema" xmlns:msdata="urn:schemas-microsoft-com:xml-msdata">
    <xsd:import namespace="http://www.w3.org/XML/1998/namespace" />
    <xsd:element name="root" msdata:IsDataSet="true">
      <xsd:complexType>
        <xsd:choice maxOccurs="unbounded">
          <xsd:element name="metadata">
            <xsd:complexType>
              <xsd:sequence>
                <xsd:element name="value" type="xsd:string" minOccurs="0" />
              </xsd:sequence>
              <xsd:attribute name="name" use="required" type="xsd:string" />
              <xsd:attribute name="type" type="xsd:string" />
              <xsd:attribute name="mimetype" type="xsd:string" />
              <xsd:attribute ref="xml:space" />
            </xsd:complexType>
          </xsd:element>
          <xsd:element name="assembly">
            <xsd:complexType>
              <xsd:attribute name="alias" type="xsd:string" />
              <xsd:attribute name="name" type="xsd:string" />
            </xsd:complexType>
          </xsd:element>
          <xsd:element name="data">
            <xsd:complexType>
              <xsd:sequence>
                <xsd:element name="value" type="xsd:string" minOccurs="0" msdata:Ordinal="1" />
                <xsd:element name="comment" type="xsd:string" minOccurs="0" msdata:Ordinal="2" />
              </xsd:sequence>
              <xsd:attribute name="name" type="xsd:string" use="required" msdata:Ordinal="1" />
              <xsd:attribute name="type" type="xsd:string" msdata:Ordinal="3" />
              <xsd:attribute name="mimetype" type="xsd:string" msdata:Ordinal="4" />
              <xsd:attribute ref="xml:space" />
            </xsd:complexType>
          </xsd:element>
          <xsd:element name="resheader">
            <xsd:complexType>
              <xsd:sequence>
                <xsd:element name="value" type="xsd:string" minOccurs="0" msdata:Ordinal="1" />
              </xsd:sequence>
              <xsd:attribute name="name" type="xsd:string" use="required" />
            </xsd:complexType>
          </xsd:element>
        </xsd:choice>
      </xsd:complexType>
    </xsd:element>
  </xsd:schema>
  <resheader name="resmimetype">
    <value>text/microsoft-resx</value>
  </resheader>
  <resheader name="version">
    <value>2.0</value>
  </resheader>
  <resheader name="reader">
    <value>System.Resources.ResXResourceReader, System.Windows.Forms, Version=4.0.0.0, Culture=neutral, PublicKeyToken=b77a5c561934e089</value>
  </resheader>
  <resheader name="writer">
    <value>System.Resources.ResXResourceWriter, System.Windows.Forms, Version=4.0.0.0, Culture=neutral, PublicKeyToken=b77a5c561934e089</value>
  </resheader>
)";
        std::set<std::string> seen;
        for (const auto& u : w.units) {
            const auto key = SingleKey(u, true, w.counts);
            if (!seen.insert(key).second) Fail("duplicate_key", "Two rows have the same key, which a resource file cannot hold.");
            if (!u.flags.empty()) w.counts.add("flags_dropped");
            out << "  <data name=\"";
            WriteXml(out, key, true);
            out << "\" xml:space=\"preserve\">\n    <value>";
            WriteXml(out, SingleValue(u, w.counts));
            out << "</value>\n";
            if (!u.comment.empty()) {
                out << "    <comment>";
                WriteXml(out, u.comment);
                out << "</comment>\n";
            }
            out << "  </data>\n";
        }
        out << "</root>\n";
        w.report.emplace_back("entries", std::to_string(w.units.size()));
        return FinishWrite(std::move(w), out.text());
    });
}
bool LooksLikeResx(Bytes bytes) {
    const auto text = SniffText(bytes, 65536);
    return XmlRootName(text) == "root" && (text.find("resmimetype") != std::string::npos || text.find("<resheader") != std::string::npos
        || (text.find("<data name=") != std::string::npos && text.find("<value>") != std::string::npos));
}
} // namespace arken::fmt::l10n
