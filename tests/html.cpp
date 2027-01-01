// sc::litehtml::html: layout, what it draws (recorded on an sc::graphics::drawing), elements found by selector,
// images from data: URIs, and how URLs resolve.
#include <sc/litehtml/html.h>

#include "sc_test.h"

#include <sc/core/base64.h>
#include <sc/qrencode/qrencode.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <variant>
#include <vector>

namespace {
    // A 3 by 2 PNG.
    const std::string png = "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAMAAAACCAIAAAASFvFNAAAAEUlEQVR4nGP4z8DAgMAgyAAAO9gF+4ea2nQAAAAASUVORK5CYII=";

    // What a drawing shows, its insets (shared SVG images) drawn as their own items.
    sc::graphics::drawing flat(const sc::graphics::drawing &picture) {
        struct expanding final : sc::graphics::drawing {
            using drawing::drawing;
            void paint_drawing(const std::shared_ptr<const sc::graphics::drawing> &shared, const sc::transform &placement) override {
                canvas::paint_drawing(shared, placement);
            }
        } out{picture.page()};
        out.draw(picture);
        return out;
    }

    template<typename Item>
    std::size_t count(const sc::graphics::drawing &picture) {
        return static_cast<std::size_t>(std::ranges::count_if(flat(picture).items(), [](const auto &item) { return std::holds_alternative<Item>(item); }));
    }

    bool has_text(const sc::graphics::drawing &shown, const std::string &word) {
        const auto picture = flat(shown);
        return std::ranges::any_of(picture.items(), [&](const auto &item) {
            const auto *text = std::get_if<sc::graphics::label>(&item);
            return text && text->text.content == word;
        });
    }
}

int main() {
    SECTION("Layout: a width in, a height out");
    {
        sc::litehtml::html page{"<html><head><title>A test</title></head><body style='margin: 0'><h1>Hello</h1><p>Some text.</p></body></html>"};
        const double height = page.layout(600);
        CHECK_LT(20.0, height);
        CHECK_EQ(page.height(), height);
        CHECK_EQ(page.title(), std::string{"A test"});
        sc::litehtml::html narrow{"<p>one two three four five six seven eight nine ten</p>"};
        CHECK_LT(narrow.layout(800), narrow.layout(60)); // wrapped onto more lines
    }

    SECTION("Drawing: words as labels, boxes as shapes");
    {
        sc::litehtml::html page{"<div style='background: #2a6f97; border: 2px solid black; padding: 4px'><b>Bold</b> words</div>"};
        page.layout(400);
        const auto picture = page.drawing();
        CHECK(has_text(picture, "Bold"));
        CHECK(has_text(picture, "words"));
        const auto bold = std::ranges::find_if(picture.items(), [](const auto &item) {
            const auto *text = std::get_if<sc::graphics::label>(&item);
            return text && text->text.content == "Bold";
        });
        CHECK_EQ(std::get<sc::graphics::label>(*bold).text.font.weight, 700);
        CHECK_LT(std::size_t{1}, count<sc::graphics::drawable>(picture)); // the background and the border
        CHECK_EQ(picture.page(), (sc::size{page.width(), page.height()}));
    }

    SECTION("Selecting elements: attributes, text and boxes");
    {
        sc::litehtml::html page{"<p id='intro'>See <a href='https://example.com'>the site</a>.</p><h2>One</h2><h2>Two</h2>"};
        page.layout(500);
        const auto links = page.select("a[href]");
        CHECK_EQ(links.size(), std::size_t{1});
        CHECK_EQ(links[0].name(), std::string{"a"});
        CHECK_EQ(links[0].attribute("href").value_or(""), std::string{"https://example.com"});
        CHECK(!links[0].attribute("title"));
        CHECK_EQ(links[0].text(), std::string{"the site"});
        CHECK_LT(10.0, links[0].box().width());
        const auto headings = page.select("h2");
        CHECK_EQ(headings.size(), std::size_t{2});
        CHECK_LT(headings[0].box().top(), headings[1].box().top());
        CHECK_EQ(page.select("#intro").size(), std::size_t{1});
        const auto list = page.select("h2, #intro, a"); // a list, in document order
        CHECK_EQ(list.size(), std::size_t{4});
        CHECK_EQ(list[0].name(), std::string{"p"});
        CHECK_EQ(list[1].name(), std::string{"a"});
        CHECK_EQ(list[3].text(), std::string{"Two"});
        CHECK(page.select("h2[").empty()); // not a selector: nothing
    }

    SECTION("Images: a data: URI's PNG, at its size or the one asked for");
    {
        sc::litehtml::html page{"<img src='" + png + "'><img src='" + png + "' width='30' height='20'><img src='missing.png'>"};
        page.layout(300);
        const auto picture = page.drawing();
        CHECK_EQ(count<sc::graphics::figure>(picture), std::size_t{2});
        const auto images = page.select("img");
        CHECK_EQ(images[0].box().width(), 3.0);
        CHECK_EQ(images[1].box().width(), 30.0);
        CHECK_EQ(images[1].box().height(), 20.0);
    }

    SECTION("A wide image shown smaller in a table cell: the column is sized for it as shown");
    {
        // 1200 by 180, shown 30 high (200 wide) at the right of a 300 wide table: it was placed as if
        // 1200 wide, past the table's right edge.
        const std::string wide = "<svg xmlns='http://www.w3.org/2000/svg' width='1200' height='180'><rect width='1200' height='180'/></svg>";
        const std::string src = "data:image/svg+xml;base64," + sc::base64::encode(wide);
        for (const std::string style: {"max-height: 30px", "height: 30px"}) {
            sc::litehtml::html page{"<table style='width: 100%'><tr><td>a</td><td style='text-align: right'><img src='" + src + "' style='" + style + "'></td></tr></table>"};
            page.layout(300);
            const auto box = page.select("img")[0].box();
            CHECK_EQ(box.height(), 30.0);
            CHECK_EQ(box.width(), 200.0);
            CHECK_LT(box.right(), 300.5);
            CHECK_LT(80.0, box.left());
        }
        // A percentage max-width lets it shrink to the cell: it fits a 150 wide table.
        sc::litehtml::html narrow{"<table style='width: 100%'><tr><td><img src='" + src + "' style='max-width: 100%'></td></tr></table>"};
        narrow.layout(150);
        CHECK_LT(narrow.select("img")[0].box().right(), 150.5);
    }

    SECTION("An image cache: documents sharing it fetch an image once and draw the same bitmap");
    {
        int fetched = 0;
        sc::litehtml::html::options settings;
        settings.fetch = [&](const std::string &url) -> std::optional<std::string> {
            ++fetched;
            return sc::litehtml::html::default_fetch(url);
        };
        const auto first_bitmap = [](sc::litehtml::html page) {
            page.layout(300);
            const auto picture = page.drawing();
            for (const auto &item: picture.items())
                if (const auto *shown = std::get_if<sc::graphics::figure>(&item)) return shown->bitmap;
            throw std::runtime_error("no image drawn");
        };
        const auto alone = first_bitmap(sc::litehtml::html{"<img src='" + png + "'>", settings});
        settings.images = sc::litehtml::image_cache{};
        const auto one = first_bitmap(sc::litehtml::html{"<img src='" + png + "'>", settings});
        const auto two = first_bitmap(sc::litehtml::html{"<p>Again</p><img src='" + png + "'>", settings});
        CHECK_EQ(fetched, 2);
        CHECK(&one.bytes() == &two.bytes());
        CHECK(&alone.bytes() != &one.bytes());
    }

    SECTION("An image given as a file on disk is read from there, even with a web base");
    {
        const auto file = std::filesystem::temp_directory_path() / ("sc-litehtml-test-" + std::to_string(std::random_device{}()) + ".png");
        { std::ofstream{file, std::ios::binary} << sc::base64::decode(png.substr(png.find(',') + 1)); }
        sc::litehtml::html::options settings;
        settings.base_url = "https://example.invalid/site/";
        settings.fetch = [](const std::string &url) -> std::optional<std::string> {
            if (url.starts_with("https://")) return std::nullopt; // no network in the test
            return sc::litehtml::html::default_fetch(url);
        };
        sc::litehtml::html page{"<img src='" + file.string() + "'><img src='/no/such/logo.png'>", settings};
        page.layout(300);
        CHECK_EQ(count<sc::graphics::figure>(page.drawing()), std::size_t{1}); // the missing one stays a web path
        CHECK_EQ(page.select("img")[0].box().width(), 3.0);
        std::filesystem::remove(file);
    }

    SECTION("An SVG image is drawn as shapes");
    {
        const std::string svg = R"(<svg xmlns="http://www.w3.org/2000/svg" width="40" height="20"><rect width="40" height="20" fill="red"/></svg>)";
        sc::litehtml::html page{"<img src='data:image/svg+xml;base64," + sc::base64::encode(svg) + "'>"};
        page.layout(300);
        CHECK_EQ(page.select("img")[0].box().width(), 40.0);
        CHECK_LT(std::size_t{0}, count<sc::graphics::drawable>(page.drawing()));

        // Shown twice, as an image and a background: read once, drawn by reference both times.
        const std::string uri = "data:image/svg+xml;base64," + sc::base64::encode(svg);
        sc::litehtml::html twice{"<img src='" + uri + "'><div style='width: 80px; height: 40px; background: url(" + uri + ") no-repeat; background-size: 80px 40px'></div>"};
        twice.layout(300);
        const auto drawn = twice.drawing();
        std::vector<const sc::graphics::inset *> insets;
        for (const auto &item: drawn.items())
            if (const auto *shared = std::get_if<sc::graphics::inset>(&item)) insets.push_back(shared);
        CHECK_EQ(insets.size(), std::size_t{2});
        if (insets.size() == 2) {
            CHECK(insets[0]->picture == insets[1]->picture);
            // Backgrounds are painted before inline content.
            CHECK_NEAR(insets[0]->bounds().width() + insets[1]->bounds().width(), 120.0, 1e-6);
            CHECK_NEAR(std::min(insets[0]->bounds().width(), insets[1]->bounds().width()), 40.0, 1e-6);
        }
    }

    SECTION("Long data: URIs are kept once, wherever the page gives them, and read as themselves");
    {
        // Over 256 characters, so taken out of the HTML and CSS (container::shortened()).
        const std::string svg = R"(<svg xmlns="http://www.w3.org/2000/svg" width="40" height="20"><!--)" + std::string(400, 'x') +
                                R"(--><rect width="40" height="20" fill="red"/></svg>)";
        const std::string uri = "data:image/svg+xml;base64," + sc::base64::encode(svg);
        std::vector<std::string> fetched;
        sc::litehtml::html::options settings;
        settings.fetch = [&](const std::string &url) -> std::optional<std::string> {
            fetched.push_back(url);
            return sc::litehtml::html::default_fetch(url);
        };
        settings.css = ".o{width:40px;height:20px;background-image:url( '" + uri + "' );background-repeat:no-repeat}";
        std::string boxes;
        for (int i = 0; i < 30; ++i) boxes += "<div class=d></div>";
        const std::string text = "<style>.d{width:40px;height:20px;background:url(\"" + uri + "\") no-repeat}</style>" + boxes +
                                 "<div class=o></div><div style='width:40px;height:20px;background:url(" + uri + ") no-repeat'></div>"
                                 "<img src=" + uri + "><img SRC = \"" + uri + "\"><p>" + uri + "</p>";
        sc::litehtml::html page{text, settings};
        page.layout(300);
        CHECK_EQ(fetched.size(), std::size_t{1});
        if (!fetched.empty()) CHECK_EQ(fetched[0], uri); // the URI itself, not the short URL
        const auto drawn = page.drawing();
        std::vector<const sc::graphics::inset *> insets;
        for (const auto &item: drawn.items())
            if (const auto *shared = std::get_if<sc::graphics::inset>(&item)) insets.push_back(shared);
        CHECK_EQ(insets.size(), std::size_t{34}); // 30 + the options' class + style="" + two <img>
        CHECK(std::ranges::all_of(insets, [&](const auto *shared) { return shared->picture == insets[0]->picture; }));
        CHECK_EQ(page.select("img")[1].box().width(), 40.0);
        // The page holds a short URL in the URI's place; attribute() gives the URI as written.
        CHECK_EQ(page.select("img")[0].attribute("src").value_or(""), uri);
        CHECK_EQ(page.select("img")[1].attribute("src").value_or(""), uri);
        CHECK(has_text(drawn, uri)); // text that isn't an image's URL stays as written

        // Documents sharing an image cache share the URIs too: fetched once for both.
        fetched.clear();
        settings.images = sc::litehtml::image_cache{};
        sc::litehtml::html header{"<img src='" + uri + "'>", settings}, body{"<div class=o></div>", settings};
        header.layout(300);
        body.layout(300);
        CHECK_EQ(fetched.size(), std::size_t{1});
        CHECK_EQ(count<sc::graphics::drawable>(header.drawing()), std::size_t{1});
        CHECK_EQ(count<sc::graphics::drawable>(body.drawing()), std::size_t{1});
    }

    SECTION("Inline <svg>: a replaced element, drawn as the SVG image of the same text is");
    {
        const std::string svg = R"(<svg xmlns="http://www.w3.org/2000/svg" width="300" height="100" viewBox="0 0 300 100">)"
                                R"(<rect x="0" y="0" width="300" height="100" fill="#eee"/>)"
                                R"(<path d="M0,90 L100,40 L200,60 L300,10" stroke="#3274d9" stroke-width="3" fill="none"/>)"
                                R"(<text x="10" y="20" font-size="12">Inline svg text</text></svg>)";
        sc::litehtml::html inline_page{"<p>Before</p>" + svg + "<p>After</p>"};
        inline_page.layout(600);
        sc::litehtml::html image_page{"<p>Before</p><img src='data:image/svg+xml;base64," + sc::base64::encode(svg) + "'><p>After</p>"};
        image_page.layout(600);
        const auto box = inline_page.select("svg")[0].box();
        CHECK_EQ(box.width(), 300.0);
        CHECK_EQ(box.height(), 100.0);
        CHECK_EQ(inline_page.height(), image_page.height());
        CHECK_EQ(inline_page.select("p")[1].box().top(), image_page.select("p")[1].box().top());
        const auto drawn = inline_page.drawing();
        CHECK_EQ(count<sc::graphics::drawable>(drawn), count<sc::graphics::drawable>(image_page.drawing())); // the rect and the path
        CHECK_LT(std::size_t{1}, count<sc::graphics::drawable>(drawn));
        // Its text drawn once, by the SVG (12 px, as it says), not also as the page's text.
        const auto labels = std::ranges::count_if(flat(drawn).items(), [](const auto &item) {
            const auto *text = std::get_if<sc::graphics::label>(&item);
            return text && text->text.content == "Inline svg text";
        });
        CHECK_EQ(labels, std::ptrdiff_t{1});

        // Sized by CSS: a width, and the height from the viewBox's proportions; HTML-written (no
        // xmlns, upper case, camelCase lost by the HTML parser) and inside other elements.
        sc::litehtml::html sized{"<style>svg { width: 100%; height: auto }</style><div style='width: 400px'><SVG VIEWBOX='0 0 200 50'>"
                                 "<linearGradient id='g'><stop offset='0' stop-color='red'/><stop offset='1' stop-color='blue'/></linearGradient>"
                                 "<rect width='200' height='50' fill='url(#g)'/></SVG></div>"};
        sized.layout(600);
        CHECK_EQ(sized.select("svg")[0].box().width(), 400.0);
        CHECK_EQ(sized.select("svg")[0].box().height(), 100.0);
        CHECK_LT(std::size_t{0}, count<sc::graphics::drawable>(sized.drawing()));

        // Sized in CSS units, as SVG reads width and height (an <img> takes pixels only).
        sc::litehtml::html units{"<svg width='50mm' height='1in' viewBox='0 0 200 100'><rect width='200' height='100'/></svg>"};
        units.layout(600);
        CHECK_NEAR(units.select("svg")[0].box().width(), 50 / 25.4 * 96, 0.5);
        CHECK_NEAR(units.select("svg")[0].box().height(), 96.0, 0.5);

        // A <symbol> in one <svg>, drawn by <use> in another: ids are the page's, as browsers have them.
        sc::litehtml::html symbols{"<svg width='0' height='0'><defs><linearGradient id='lg'><stop offset='0' stop-color='#0a0'/></linearGradient></defs>"
                                   "<symbol id='sy' viewBox='0 0 100 100'><circle cx='50' cy='50' r='40' fill='url(#lg)'/></symbol></svg>"
                                   "<svg width='80' height='80'><use href='#sy' width='80' height='80'/></svg>"
                                   "<svg width='80' height='80'><use xlink:href='#sy' width='80' height='80'/></svg>"};
        symbols.layout(300);
        const auto used = flat(symbols.drawing());
        CHECK_EQ(count<sc::graphics::drawable>(used), std::size_t{2});
        for (const auto &item: used.items())
            if (const auto *circle = std::get_if<sc::graphics::drawable>(&item)) CHECK_NEAR(circle->bounds().width(), 64.0, 0.5); // the symbol's viewBox fitted

        // What's inside doesn't reach the page: no title, no script text, no style for the HTML;
        // a nested <svg> is part of the outer one; the page's own elements after it stay.
        sc::litehtml::html inside{"<title>Page</title><svg width='10' height='10'><title>Tip</title><style>p { color: red }</style>"
                                  "<script>var x = 1;</script><svg width='5' height='5'><rect width='5' height='5'/></svg></svg>"
                                  "<p id='after'>after</p><svg width='20' height='20'/>"};
        inside.layout(300);
        CHECK_EQ(inside.title(), std::string{"Page"});
        CHECK_EQ(inside.select("svg").size(), std::size_t{2});
        CHECK_EQ(inside.select("svg")[1].box().width(), 20.0);
        CHECK(!has_text(inside.drawing(), "var x = 1;"));
        CHECK(has_text(inside.drawing(), "after"));
        CHECK_EQ(inside.select("#after").size(), std::size_t{1});

        // Not an <svg> element: text that looks like one, and a page without any.
        sc::litehtml::html text{"<p>&lt;svg width='10'&gt;</p><textarea><svg></svg></textarea>"};
        text.layout(300);
        CHECK(text.select("svg").empty());
    }

    SECTION("Inline <svg>: sc-webframe's charts, fitted to the width as their style asks");
    {
        for (const std::string name: {"line", "bar", "area", "heatmap"}) {
            std::ifstream in{std::string{SC_TEST_CHARTS} + "/" + name + ".html", std::ios::binary};
            const std::string chart{std::istreambuf_iterator<char>{in}, {}};
            CHECK(!chart.empty());
            // 640 wide; max-width: 100% in a 400 px column less the <figure>'s 40 px margins, the
            // height from the viewBox.
            sc::litehtml::html page{"<div style='width: 400px'>" + chart + "</div>"};
            page.layout(800);
            const auto svgs = page.select("svg");
            CHECK_EQ(svgs.size(), std::size_t{1});
            const auto view_box = svgs[0].attribute("viewBox").value_or(svgs[0].attribute("viewbox").value_or(""));
            const double height = std::stod(view_box.substr(view_box.rfind(' ') + 1));
            CHECK_EQ(svgs[0].box().width(), 320.0);
            CHECK_NEAR(svgs[0].box().height(), height / 2, 0.5);
            const auto drawn = page.drawing();
            CHECK_LT(std::size_t{4}, count<sc::graphics::drawable>(drawn));
            CHECK(!has_text(drawn, "{")); // the chart's data, a script, isn't drawn
        }
    }

    SECTION("CSS radial-gradient(): a radial gradient fill, a circle or an ellipse");
    {
        sc::litehtml::html page{"<body style='margin:0'><div style='width:200px;height:100px;background:radial-gradient(circle closest-side, white, blue)'></div>"
                                "<div style='width:200px;height:100px;background:radial-gradient(closest-side, white, red)'></div></body>"};
        page.layout(300);
        std::vector<sc::graphics::gradient> found;
        const auto drawn = flat(page.drawing());
        for (const auto &item: drawn.items())
            if (const auto *shape = std::get_if<sc::graphics::drawable>(&item); shape && shape->appearance.fill().gradient())
                found.push_back(*shape->appearance.fill().gradient());
        CHECK_EQ(found.size(), std::size_t{2});
        if (found.size() == 2 && found[0].radial() && found[1].radial()) {
            const auto &circle = *found[0].radial(), &ellipse = *found[1].radial();
            CHECK_NEAR(circle.offset_of({100, 50}).value_or(-1), 0.0, 1e-6); // the box's centre
            CHECK_NEAR(circle.offset_of({150, 50}).value_or(-1), 1.0, 1e-6); // closest side: 50 away
            CHECK_NEAR(circle.offset_of({100, 100}).value_or(-1), 1.0, 1e-6);
            CHECK_NEAR(ellipse.offset_of({200, 150}).value_or(-1), 1.0, 1e-6); // 100 wide, 50 high
            CHECK_NEAR(ellipse.offset_of({100, 125}).value_or(-1), 0.5, 1e-6);
            CHECK(found[1].colour_at(sc::point{100, 150}) == sc::color::White);
        } else {
            CHECK(false); // both radial
        }
    }

    SECTION("CSS transform: rotate, scale, skew and matrix drawn through it, about transform-origin; translations in layout");
    {
        // The box's bounds as drawn (insets expanded), and whether it went into an inset.
        struct drawn_box {
            sc::rect box;
            bool inset = false;
        };
        const auto drawn = [](const std::string &style) {
            sc::litehtml::html page{"<body style='margin:0'><div style='width:100px;height:50px;background:#f00;" + style + "'></div></body>"};
            page.layout(300);
            const auto picture = page.drawing();
            drawn_box out;
            for (const auto &item: picture.items()) out.inset = out.inset || std::holds_alternative<sc::graphics::inset>(item);
            const auto expanded = flat(picture);
            for (const auto &item: expanded.items())
                if (const auto *shape = std::get_if<sc::graphics::drawable>(&item)) out.box = shape->bounds();
            return out;
        };
        const auto near = [](const sc::rect &box, const double left, const double top, const double width, const double height) {
            return std::abs(box.left() - left) < 1e-3 && std::abs(box.top() - top) < 1e-3 && std::abs(box.width() - width) < 1e-3 &&
                   std::abs(box.height() - height) < 1e-3;
        };
        auto box = drawn("transform:rotate(90deg)"); // about its middle (50, 25)
        CHECK(box.inset);
        CHECK(near(box.box, 25, -25, 50, 100));
        CHECK(near(drawn("transform:rotate(90deg);transform-origin:0 0").box, -50, 0, 50, 100));
        CHECK(near(drawn("transform:rotate(0.25turn);transform-origin:left top").box, -50, 0, 50, 100));
        CHECK(near(drawn("transform:rotate(90deg);transform-origin:right bottom").box, 100, -50, 50, 100));
        CHECK(near(drawn("transform:scale(2)").box, -50, -25, 200, 100));
        CHECK(near(drawn("transform:scale(50%, 2);transform-origin:0 0").box, 0, 0, 50, 100));
        CHECK(near(drawn("transform:skewX(45deg);transform-origin:0 0").box, 0, 0, 150, 50));
        CHECK(near(drawn("transform:matrix(1, 0, 0, 1, 10, 20)").box, 10, 20, 100, 50));
        CHECK(near(drawn("transform:translate(50%) rotate(90deg)").box, 75, -25, 50, 100)); // percentages of the box
        // Translations alone move the box in layout, as upstream does: no inset.
        box = drawn("transform:translate(10px, 5px)");
        CHECK(!box.inset);
        CHECK(near(box.box, 10, 5, 100, 50));
        // Not a transform: ignored.
        box = drawn("transform:rotate(10px)");
        CHECK(!box.inset);
        CHECK(near(box.box, 0, 0, 100, 50));
        CHECK(!drawn("transform:rotate(90deg);transform:none").inset);

        // Text turns and grows with it: the inset's drawing holds it as written.
        sc::litehtml::html text{"<body style='margin:0;font-size:10px'><div style='transform:scale(3)'>Made up</div></body>"};
        text.layout(300);
        const auto grown = flat(text.drawing());
        bool found = false;
        for (const auto &item: grown.items())
            if (const auto *label = std::get_if<sc::graphics::label>(&item)) {
                found = true;
                CHECK_NEAR(label->text.font.size, 30.0, 1e-3);
            }
        CHECK(found);

        // A clip from outside stays outside: on the inset, in the page's coordinates, not turned.
        sc::litehtml::html clipped{"<body style='margin:0'><div style='width:100px;height:50px;overflow:hidden'>"
                                   "<div style='width:100px;height:50px;background:#f00;transform:rotate(90deg)'></div></div></body>"};
        clipped.layout(300);
        const auto outer = clipped.drawing();
        const sc::graphics::inset *placed = nullptr;
        for (const auto &item: outer.items())
            if (const auto *found_inset = std::get_if<sc::graphics::inset>(&item)) placed = found_inset;
        CHECK(placed != nullptr && placed->clip.has_value());
        if (placed && placed->clip) {
            CHECK(near(placed->clip->bounds(), 0, 0, 100, 50));
            for (const auto &item: placed->picture->items())
                if (const auto *shape = std::get_if<sc::graphics::drawable>(&item)) CHECK(!shape->clip.has_value());
        }
    }

    SECTION("Flex gap: gap, row-gap and column-gap between items and lines");
    {
        const auto lefts = [](const sc::litehtml::html &page, const std::string &selector) {
            std::vector<double> out;
            for (const auto &found: page.select(selector)) out.push_back(found.box().left());
            return out;
        };
        const auto tops = [](const sc::litehtml::html &page, const std::string &selector) {
            std::vector<double> out;
            for (const auto &found: page.select(selector)) out.push_back(found.box().top());
            return out;
        };
        const std::string items = "<i></i><i></i><i></i>";
        const std::string css = "<style>body { margin: 0 } i { display: block; width: 50px; height: 20px }</style>";

        // Between items on a row, not before the first or after the last.
        sc::litehtml::html row{css + "<div style='display: flex; gap: 10px'>" + items + "</div>"};
        row.layout(400);
        CHECK(lefts(row, "i") == std::vector<double>({0, 60, 120}));

        // column-gap alone, as a percentage of the width; normal is none; the old grid-column-gap name.
        sc::litehtml::html percent{css + "<div style='display: flex; width: 200px; column-gap: 10%'>" + items + "</div>"
                                   "<div id='normal' style='display: flex; gap: normal'>" + items + "</div>"
                                   "<div id='old' style='display: flex; grid-column-gap: 4px'>" + items + "</div>"};
        percent.layout(400);
        CHECK(lefts(percent, "div:first-child i") == std::vector<double>({0, 70, 140}));
        CHECK(lefts(percent, "#normal i") == std::vector<double>({0, 50, 100}));
        CHECK(lefts(percent, "#old i") == std::vector<double>({0, 54, 108}));

        // Wrapping: the gap counts when a line fills (50 + 10 + 50 > 100), and row-gap parts the lines.
        sc::litehtml::html wrap{css + "<div style='display: flex; flex-wrap: wrap; width: 100px; gap: 5px 10px'>" + items + "</div><p>x</p>"};
        wrap.layout(400);
        CHECK(lefts(wrap, "i") == std::vector<double>({0, 0, 0}));
        CHECK(tops(wrap, "i") == std::vector<double>({0, 25, 50}));
        CHECK_EQ(wrap.select("div")[0].box().height(), 70.0);
        sc::litehtml::html two{css + "<div style='display: flex; flex-wrap: wrap; width: 115px; gap: 5px 10px'>" + items + "</div>"};
        two.layout(400);
        CHECK(lefts(two, "i") == std::vector<double>({0, 60, 0}));
        CHECK(tops(two, "i") == std::vector<double>({0, 0, 25}));

        // A column: row-gap between the items, in the container's height.
        sc::litehtml::html column{css + "<div style='display: flex; flex-direction: column; row-gap: 8px'>" + items + "</div>"};
        column.layout(400);
        CHECK(tops(column, "i") == std::vector<double>({0, 28, 56}));
        CHECK_EQ(column.select("div")[0].box().height(), 76.0);

        // Growing items share what the gaps leave; centred items stay centred with them.
        sc::litehtml::html grow{css + "<div style='display: flex; width: 220px; gap: 10px'><b style='flex: 1'></b><b style='flex: 1'></b></div>"
                                "<div style='display: flex; width: 220px; gap: 20px; justify-content: center'>" + items + "</div>"};
        grow.layout(400);
        CHECK_EQ(grow.select("b")[0].box().width(), 105.0);
        CHECK_EQ(grow.select("b")[1].box().left(), 115.0);
        CHECK(lefts(grow, "div:last-child i") == std::vector<double>({15, 85, 155}));

        // sc-webframe's chart legend: centred, wrapping, gap: .25rem 1rem.
        sc::litehtml::html legend{"<style>body { margin: 0 }</style><div style='display:flex;flex-wrap:wrap;justify-content:center;"
                                  "gap:.25rem 1rem;margin-top:.5rem;font-size:.875rem'><span id='a'>sent</span><span id='b'>failed</span></div>"};
        legend.layout(400);
        CHECK_NEAR(legend.select("#b")[0].box().left() - legend.select("#a")[0].box().right(), 16.0, 0.01);
    }

    SECTION("qr: images: a QR code from the URI's data, drawn as shapes, shaped as a data: URI");
    {
        const std::string link = "https://example.com/invoice/123";
        const int modules = sc::qrencode::code{link}.size();
        // Percent-encoded text, 4 px a module with a quiet zone of 4.
        sc::litehtml::html page{"<img src='qr:,https%3A%2F%2Fexample.com%2Finvoice%2F123'>"};
        page.layout(600);
        CHECK_EQ(page.select("img")[0].box().width(), 4.0 * (modules + 8));
        CHECK_LT(std::size_t{0}, count<sc::graphics::drawable>(page.drawing())); // shapes, not a bitmap
        CHECK_EQ(count<sc::graphics::figure>(page.drawing()), std::size_t{0});
        // Base64, settings, the size CSS gives it, no comma at all; and a custom fetch doesn't stop it.
        sc::litehtml::html::options offline;
        offline.fetch = [](const std::string &) -> std::optional<std::string> { return std::nullopt; };
        sc::litehtml::html more{"<img src='qr:;base64," + sc::base64::encode(link) + "'>"
                           "<img src='qr:margin=0;correction=h,https%3A%2F%2Fexample.com%2Finvoice%2F123'>"
                           "<img src='qr:,hello' style='width: 25mm'><img src='qr:hello'>", offline};
        more.layout(600);
        const auto images = more.select("img");
        CHECK_EQ(images[0].box().width(), 4.0 * (modules + 8));
        CHECK_EQ(images[1].box().width(), 4.0 * sc::qrencode::code(link, sc::qrencode::correction::high).size()); // no quiet zone
        CHECK_NEAR(images[2].box().width(), 25 * 96 / 25.4, 0.01);
        CHECK_EQ(images[3].box().width(), 4.0 * (sc::qrencode::code{"hello"}.size() + 8));
        // Mistakes are errors naming the image, not a document with a code missing.
        CHECK_THROWS_AS(sc::litehtml::html("<img src='qr:colour=red,x'>"), std::invalid_argument);
        CHECK_THROWS_AS(sc::litehtml::html("<img src='qr:correction=Z,x'>"), std::invalid_argument);
        CHECK_THROWS_AS(sc::litehtml::html("<img src='qr:margin=-1,x'>"), std::invalid_argument);
        CHECK_THROWS_AS(sc::litehtml::html("<img src='qr:,'>"), std::invalid_argument);
        CHECK_THROWS_AS(sc::litehtml::html("<img src='qr:," + std::string(3000, '7') + std::string(3000, 'x') + "'>"), std::invalid_argument);
        try {
            sc::litehtml::html bad{"<p>Text</p><img src='qr:colour=red,x'>"};
        } catch (const std::invalid_argument &problem) {
            CHECK(std::string{problem.what()}.find("qr:colour=red,x: unknown setting 'colour=red'") != std::string::npos);
        }
    }

    SECTION("Stylesheets: the options' CSS, and one fetched");
    {
        sc::litehtml::html::options settings;
        settings.css = "p { font-size: 30px }";
        settings.fetch = [](const std::string &url) -> std::optional<std::string> {
            if (url == "/styles/site.css") return "h1 { font-weight: 300 }";
            return std::nullopt;
        };
        settings.base_url = "/styles/";
        sc::litehtml::html page{"<link rel='stylesheet' href='site.css'><h1>Light</h1><p>Big</p>", settings};
        page.layout(400);
        const auto picture = page.drawing();
        for (const auto &item: picture.items()) {
            if (const auto *text = std::get_if<sc::graphics::label>(&item)) {
                if (text->text.content == "Big") CHECK_EQ(text->text.font.size, 30.0);
                if (text->text.content == "Light") CHECK_EQ(text->text.font.weight, 300);
            }
        }
    }

    SECTION("The options' CSS wins over the document's stylesheets and attributes, not over its style=\"\"");
    {
        // Html2Pdf's stylesheet overrides a page's own CSS, and a cell's own text-align still counts
        // (sc-mdpdf's right-aligned columns and page numbers).
        sc::litehtml::html::options settings;
        settings.css = "td { text-align: left } .forced { text-align: left !important }";
        const std::string cells = "<table style='width: 300px'><tr><td style='text-align: right'>Inline</td></tr>"
                                  "<tr><td class='styled'>Styled</td></tr><tr><td align='right'>Attribute</td></tr>"
                                  "<tr><td class='forced' style='text-align: right'>Forced</td></tr></table>";
        sc::litehtml::html page{"<style>.styled { text-align: right }</style>" + cells, settings};
        page.layout(400);
        const auto picture = page.drawing();
        std::map<std::string, double> left;
        for (const auto &item: picture.items())
            if (const auto *text = std::get_if<sc::graphics::label>(&item)) left[text->text.content] = text->text.position.x();
        CHECK_LT(200.0, left["Inline"]);
        CHECK_LT(left["Styled"], 50.0);
        CHECK_LT(left["Attribute"], 50.0);
        CHECK_LT(left["Forced"], 50.0);
    }

    SECTION("A table's text is the size of the text around it, as in browsers");
    {
        // Also without a <!DOCTYPE html> (quirks mode, where browsers give tables "medium"): pages
        // print fragments.
        for (const std::string doctype: {"<!DOCTYPE html>", ""}) {
            sc::litehtml::html page{doctype + "<body style='font-size: 10pt'><p>Words</p><table><tr><td>Cell</td></tr></table></body>"};
            page.layout(400);
            double words = 0, cell = 0;
            const auto picture = page.drawing(); // kept: items() refers into it
            for (const auto &item: picture.items())
                if (const auto *text = std::get_if<sc::graphics::label>(&item)) (text->text.content == "Cell" ? cell : words) = text->text.font.size;
            CHECK_LT(0.0, words);
            CHECK_EQ(cell, words);
        }
    }

    SECTION("Built-in fonts: CSS families as Helvetica, Times or Courier, Adobe's widths");
    {
        sc::litehtml::html::options settings;
        settings.builtin_fonts = true;
        sc::litehtml::html page{"<p style='font-family: Arial'>Sans</p><p style='font-family: serif'>Serif</p>"
                           "<p style='font-family: monospace'>Mono</p><p style='font-family: Unheardof, sans-serif'>Fallen</p>"
                           "<p style='font-family: Helvetica; font-size: 10px'><span id='wai'>Wai</span></p>", settings};
        page.layout(400);
        const auto picture = page.drawing();
        std::map<std::string, std::string> families;
        for (const auto &item: picture.items())
            if (const auto *text = std::get_if<sc::graphics::label>(&item)) families[text->text.content] = text->text.font.family;
        CHECK_EQ(families["Sans"], std::string{"Helvetica"});
        CHECK_EQ(families["Serif"], std::string{"Times"});
        CHECK_EQ(families["Mono"], std::string{"Courier"});
        CHECK_EQ(families["Fallen"], std::string{"Helvetica"});
        const auto wai = page.select("#wai");
        CHECK_EQ(wai.size(), std::size_t{1});
        CHECK_LT(std::abs(wai[0].box().width() - (944 + 556 + 222) * 10 / 1000.0), 0.01); // Adobe's, whatever is installed
    }

    SECTION("position: relative on an inline element moves its text and background together, once");
    {
        sc::litehtml::html page{"<!DOCTYPE html><body style='font-size: 10pt'><p>plain <span style='position: relative; top: 20px; left: 40px; "
                           "background: yellow'>moved</span> after</p><p>plain <span style='background: yellow'>moved</span> after</p></body>"};
        page.layout(400);
        const auto picture = page.drawing();
        std::vector<sc::point> words;
        std::vector<sc::rect> backgrounds;
        for (const auto &item: picture.items()) {
            if (const auto *text = std::get_if<sc::graphics::label>(&item); text && text->text.content == "moved") words.push_back(text->text.position);
            if (const auto *box = std::get_if<sc::graphics::drawable>(&item)) backgrounds.push_back(box->bounds());
        }
        CHECK_EQ(words.size(), std::size_t{2});
        CHECK_EQ(backgrounds.size(), std::size_t{2});
        if (words.size() == 2 && backgrounds.size() == 2) {
            // The relative span is drawn after the rest; sorted by x, the moved one comes second.
            std::ranges::sort(words, {}, [](const sc::point &p) { return p.x(); });
            std::ranges::sort(backgrounds, {}, [](const sc::rect &r) { return r.left(); });
            CHECK_EQ(words[1].x() - words[0].x(), 40.0);
            CHECK_EQ(backgrounds[1].left() - backgrounds[0].left(), 40.0);
            // Each word sits on its background the same way: they moved together.
            CHECK_EQ(words[1].x() - backgrounds[1].left(), words[0].x() - backgrounds[0].left());
            CHECK_EQ(words[1].y() - backgrounds[1].top(), words[0].y() - backgrounds[0].top());
        }
    }

    SECTION("Drawing through a transform: px to points");
    {
        sc::litehtml::html page{"<div style='width: 100px; height: 40px; background: black'></div>"};
        page.layout(200);
        sc::graphics::drawing points;
        page.draw(points, sc::transform::scale(0.75));
        const auto box = points.bounds();
        CHECK_LT(std::abs(box.width() - 75), 0.01);
        CHECK_LT(std::abs(box.height() - 30), 0.01);
    }

    SECTION("Resolving URLs");
    {
        using sc::litehtml::html;
        CHECK_EQ(html::resolve("img/a.png", "https://example.com/docs/page.html"), std::string{"https://example.com/docs/img/a.png"});
        CHECK_EQ(html::resolve("../a.png", "https://example.com/docs/sub/"), std::string{"https://example.com/docs/a.png"});
        CHECK_EQ(html::resolve("/a.png", "https://example.com/docs/"), std::string{"https://example.com/a.png"});
        CHECK_EQ(html::resolve("//cdn.example.com/a.png", "https://example.com/"), std::string{"https://cdn.example.com/a.png"});
        CHECK_EQ(html::resolve("https://other.org/x", "https://example.com/"), std::string{"https://other.org/x"});
        CHECK_EQ(html::resolve("data:image/png;base64,AA", "https://example.com/"), std::string{"data:image/png;base64,AA"});
        CHECK_EQ(html::resolve("a.png", "/srv/site/index.html"), std::string{"/srv/site/a.png"});
        CHECK_EQ(html::resolve("a.png", ""), std::string{"a.png"});
        CHECK_EQ(html::default_fetch("data:text/plain,hi").value_or(""), std::string{"hi"});
        CHECK(!html::default_fetch("/no/such/file.css"));
    }
    TEST_SUMMARY();
}
