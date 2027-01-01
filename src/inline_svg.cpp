#include "inline_svg.h"

#include "gumbo.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <memory>
#include <set>
#include <map>

namespace sc::litehtml::detail {
    namespace {
        std::string lowered(std::string_view text) {
            std::string out{text};
            std::ranges::transform(out, out.begin(), [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return out;
        }

        std::string trimmed(std::string_view text) {
            const auto start = text.find_first_not_of(" \t\r\n\f");
            if (start == std::string_view::npos) return {};
            const auto end = text.find_last_not_of(" \t\r\n\f");
            return std::string{text.substr(start, end - start + 1)};
        }

        void escape(std::string &out, std::string_view text, const bool attribute) {
            for (const char c: text) {
                switch (c) {
                    case '&': out += "&amp;"; break;
                    case '<': out += "&lt;"; break;
                    case '>': out += "&gt;"; break;
                    case '"':
                        if (attribute) out += "&quot;";
                        else out += c;
                        break;
                    default: out += c;
                }
            }
        }

        std::string_view piece(const GumboStringPiece &text) { return {text.data, text.length}; }

        // An element's name as XML has it: SVG's camelCase (linearGradient, foreignObject).
        std::string name_of(const GumboElement &element) {
            std::string name;
            if (element.tag != GUMBO_TAG_UNKNOWN) {
                name = gumbo_normalized_tagname(element.tag);
            } else if (element.original_tag.length) {
                GumboStringPiece tag = element.original_tag;
                gumbo_tag_from_original_text(&tag);
                name = lowered(piece(tag));
            }
            if (element.tag_namespace == GUMBO_NAMESPACE_SVG) {
                const GumboStringPiece lower{name.data(), name.size()};
                if (const char *svg = gumbo_normalize_svg_tagname(&lower)) name = svg;
            }
            return name;
        }

        // An attribute's name as XML has it: gumbo keeps xlink:href as href in the xlink namespace.
        std::string name_of(const GumboAttribute &attribute) {
            switch (attribute.attr_namespace) {
                case GUMBO_ATTR_NAMESPACE_XLINK: return std::string{"xlink:"} + attribute.name;
                case GUMBO_ATTR_NAMESPACE_XML: return std::string{"xml:"} + attribute.name;
                case GUMBO_ATTR_NAMESPACE_XMLNS: return std::strcmp(attribute.name, "xmlns") == 0 ? "xmlns" : std::string{"xmlns:"} + attribute.name;
                default: return attribute.name;
            }
        }

        struct writer {
            bool xlink = false; // an xlink: attribute somewhere, which needs its namespace declared
            // Each element with an id, as XML: the first of each id, across the page's SVGs.
            std::map<std::string, std::string> *ids = nullptr;
            std::vector<std::string> own; // the ids in this SVG

            void element(std::string &out, const GumboNode &node) {
                const auto &element = node.v.element;
                const auto name = name_of(element);
                if (name == "script") return; // a chart's data for its page script, say: nothing to draw
                const auto start = out.size();
                const char *id = nullptr;
                if (const GumboAttribute *attribute = gumbo_get_attribute(&element.attributes, "id")) id = attribute->value;
                serialise(out, element, name);
                if (id && *id) {
                    own.emplace_back(id);
                    if (ids) ids->try_emplace(id, out.substr(start));
                }
            }

            void serialise(std::string &out, const GumboElement &element, const std::string &name) {
                out += '<';
                out += name;
                for (unsigned i = 0; i < element.attributes.length; ++i) {
                    const auto &attribute = *static_cast<const GumboAttribute *>(element.attributes.data[i]);
                    const auto attribute_name = name_of(attribute);
                    if (attribute.attr_namespace == GUMBO_ATTR_NAMESPACE_XLINK) xlink = true;
                    if (attribute_name == "xmlns:xlink") continue; // declared on the root
                    out += ' ';
                    out += attribute_name;
                    out += "=\"";
                    escape(out, attribute.value, true);
                    out += '"';
                }
                if (element.children.length == 0) {
                    out += "/>";
                    return;
                }
                out += '>';
                children(out, element);
                out += "</";
                out += name;
                out += '>';
            }

            void children(std::string &out, const GumboElement &element) {
                for (unsigned i = 0; i < element.children.length; ++i) {
                    const auto &child = *static_cast<const GumboNode *>(element.children.data[i]);
                    switch (child.type) {
                        case GUMBO_NODE_ELEMENT:
                        case GUMBO_NODE_TEMPLATE: this->element(out, child); break;
                        case GUMBO_NODE_TEXT:
                        case GUMBO_NODE_CDATA:
                        case GUMBO_NODE_WHITESPACE: escape(out, child.v.text.text, false); break;
                        default: break; // comments
                    }
                }
            }
        };

        // The ids an SVG's XML refers to: href="#id" (xlink:href too) and url(#id).
        std::vector<std::string> references(const std::string_view xml) {
            std::vector<std::string> out;
            for (const auto &[opening, closing]: {std::pair{std::string_view{"href=\"#"}, '"'}, std::pair{std::string_view{"url(#"}, ')'}}) {
                for (auto at = xml.find(opening); at != std::string_view::npos; at = xml.find(opening, at + 1)) {
                    const auto start = at + opening.size();
                    const auto end = xml.find(closing, start);
                    if (end == std::string_view::npos) break;
                    out.emplace_back(trimmed(xml.substr(start, end - start)));
                }
            }
            return out;
        }

        // Where a node's source ends: after its end tag, else after the last of its children's.
        std::size_t end_of(const GumboNode &node, const char *base) {
            if (node.type == GUMBO_NODE_ELEMENT || node.type == GUMBO_NODE_TEMPLATE) {
                const auto &element = node.v.element;
                if (element.original_end_tag.length)
                    return static_cast<std::size_t>(element.original_end_tag.data - base) + element.original_end_tag.length;
                std::size_t end = element.original_tag.length ? static_cast<std::size_t>(element.original_tag.data - base) + element.original_tag.length : 0;
                for (unsigned i = 0; i < element.children.length; ++i)
                    end = std::max(end, end_of(*static_cast<const GumboNode *>(element.children.data[i]), base));
                return end;
            }
            if (node.type == GUMBO_NODE_DOCUMENT) return 0;
            const auto &text = node.v.text;
            return text.original_text.length ? static_cast<std::size_t>(text.original_text.data - base) + text.original_text.length : 0;
        }

        struct outermost {
            const GumboNode *node;
            std::size_t start, start_end, end; // the start tag's [start, start_end), the element's end
        };

        void find_svg(const GumboNode &node, const char *base, std::vector<outermost> &found) {
            if (node.type != GUMBO_NODE_ELEMENT && node.type != GUMBO_NODE_TEMPLATE) return;
            const auto &element = node.v.element;
            if (element.tag == GUMBO_TAG_SVG && element.tag_namespace == GUMBO_NAMESPACE_SVG) {
                if (element.original_tag.length >= 4) { // written in the source, not made up by the parser
                    const auto start = static_cast<std::size_t>(element.original_tag.data - base);
                    found.push_back({&node, start, start + element.original_tag.length, std::max(start + element.original_tag.length, end_of(node, base))});
                }
                return; // an <svg> inside is part of this one
            }
            for (unsigned i = 0; i < element.children.length; ++i) find_svg(*static_cast<const GumboNode *>(element.children.data[i]), base, found);
        }
    }

    bool svg_source::sets(const std::string_view property) const {
        for (const auto &[name, value]: attributes) {
            if (name == property) return true;
            if (name != "style") continue;
            std::size_t start = 0;
            while (start < value.size()) {
                auto end = value.find(';', start);
                if (end == std::string::npos) end = value.size();
                const std::string_view declaration{value.data() + start, end - start};
                start = end + 1;
                const auto colon = declaration.find(':');
                if (colon != std::string_view::npos && lowered(trimmed(declaration.substr(0, colon))) == property) return true;
            }
        }
        return false;
    }

    std::string svg_source::xml(const std::vector<std::pair<std::string, std::string> > &extra) const {
        std::string out = "<svg";
        for (const auto *list: {&attributes, &extra}) {
            for (const auto &[name, value]: *list) {
                out += ' ';
                out += name;
                out += "=\"";
                escape(out, value, true);
                out += '"';
            }
        }
        out += '>';
        out += inside;
        out += "</svg>";
        return out;
    }

    html_without_svg take_svg(const std::string_view html) {
        html_without_svg result;
        // Only when there may be one: a page without has nothing to parse twice.
        const auto has_svg = std::ranges::search(html, std::string_view{"<svg"}, [](const char a, const char b) {
            return std::tolower(static_cast<unsigned char>(a)) == b;
        });
        if (has_svg.empty()) {
            result.html = html;
            return result;
        }
        const std::unique_ptr<GumboOutput, void (*)(GumboOutput *)> output{gumbo_parse_with_options(&kGumboDefaultOptions, html.data(), html.size()),
                                                                          [](GumboOutput *done) { gumbo_destroy_output(&kGumboDefaultOptions, done); }};
        std::vector<outermost> found;
        find_svg(*output->root, html.data(), found);
        std::size_t copied = 0;
        std::map<std::string, std::string> ids; // every SVG's elements with ids, for the others to use
        std::vector<std::vector<std::string> > own; // each SVG's own ids
        for (const auto &svg: found) {
            if (svg.start < copied) continue; // can't be: outermost ones don't overlap
            const auto &element = svg.node->v.element;
            writer write;
            write.ids = &ids;
            svg_source source;
            bool has_xmlns = false;
            for (unsigned i = 0; i < element.attributes.length; ++i) {
                const auto &attribute = *static_cast<const GumboAttribute *>(element.attributes.data[i]);
                auto name = name_of(attribute);
                if (attribute.attr_namespace == GUMBO_ATTR_NAMESPACE_XLINK) write.xlink = true;
                if (name == "xmlns:xlink") continue;
                has_xmlns = has_xmlns || name == "xmlns";
                source.attributes.emplace_back(std::move(name), attribute.value);
            }
            if (!has_xmlns) source.attributes.insert(source.attributes.begin(), {"xmlns", "http://www.w3.org/2000/svg"});
            write.children(source.inside, element);
            if (write.xlink) source.attributes.emplace_back("xmlns:xlink", "http://www.w3.org/1999/xlink");

            // The HTML keeps the start tag, marked, and an empty element: <svg data-sc-inline-svg="0" ...></svg>.
            const std::string_view tag = html.substr(svg.start, svg.start_end - svg.start);
            result.html += html.substr(copied, svg.start - copied);
            result.html += tag.substr(0, 4);
            result.html += std::string{" "} + inline_svg_attribute + "=\"" + std::to_string(result.svgs.size()) + "\"";
            result.html += tag.substr(4);
            if (!tag.ends_with("/>")) result.html += "</svg>";
            copied = svg.end;
            result.svgs.push_back(std::move(source));
            own.push_back(std::move(write.own));
        }
        result.html += html.substr(copied);

        // What an SVG uses from another on the page (a <symbol> in a hidden <svg>, drawn by <use> in
        // the others, as browsers share ids across the document): copied into its <defs>, with
        // what that uses in turn.
        for (std::size_t i = 0; i < result.svgs.size(); ++i) {
            auto &source = result.svgs[i];
            std::set<std::string> have{own[i].begin(), own[i].end()};
            std::string borrowed;
            std::vector<std::string> wanted = references(source.inside);
            while (!wanted.empty()) {
                const std::string id = std::move(wanted.back());
                wanted.pop_back();
                if (have.contains(id)) continue;
                const auto found_id = ids.find(id);
                if (found_id == ids.end()) continue;
                have.insert(id);
                borrowed += found_id->second;
                for (auto &more: references(found_id->second)) wanted.push_back(std::move(more));
            }
            if (borrowed.empty()) continue;
            source.inside += "<defs>" + borrowed + "</defs>";
            const bool declared = std::ranges::any_of(source.attributes, [](const auto &attribute) { return attribute.first == "xmlns:xlink"; });
            if (!declared && borrowed.find("xlink:") != std::string::npos) source.attributes.emplace_back("xmlns:xlink", "http://www.w3.org/1999/xlink");
        }
        return result;
    }
}
