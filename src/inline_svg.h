#pragma once

// Inline <svg> in HTML, drawn as browsers do: a replaced element (an image) whose picture is the SVG
// subtree read by sc::graphics::drawing::from_svg, as an <img> of an SVG file is. Not installed.

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sc::litehtml::detail {
    // An <svg> taken out of the HTML: its root's attributes and everything inside it, as XML.
    struct svg_source {
        std::vector<std::pair<std::string, std::string> > attributes; // the root's, in order, xmlns among them
        std::string inside;

        // Whether the root sets this property, as an attribute or in its style="...".
        [[nodiscard]] bool sets(std::string_view property) const;

        // The SVG document, with extra attributes on its root (what it inherits from the page).
        [[nodiscard]] std::string xml(const std::vector<std::pair<std::string, std::string> > &extra = {}) const;
    };

    // HTML whose outermost <svg> elements are emptied, each one's start tag marked with
    // inline_svg_attribute (its index in svgs), and the SVGs taken out.
    struct html_without_svg {
        std::string html;
        std::vector<svg_source> svgs;
    };

    inline constexpr const char *inline_svg_attribute = "data-sc-inline-svg";

    // Parses the HTML as litehtml does (its gumbo) and takes the SVGs out; the HTML unchanged, with
    // none, when it has no <svg>.
    [[nodiscard]] html_without_svg take_svg(std::string_view html);
}
