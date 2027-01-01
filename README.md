# simply-cpp-litehtml

HTML and CSS laid out by [litehtml](https://github.com/litehtml/litehtml) and
drawn on any `sc::graphics::canvas` from
[sc-graphics](https://github.com/roelofrossouw/simply-cpp-graphics): an
`sc::pdflite::writer`, an `sc::image::picture`, an `sc::graphics::drawing` (and so SVG).
[sc-html2pdf](https://github.com/roelofrossouw/simply-cpp-html2pdf) builds on
it to write HTML as pages of a PDF.

**Documentation:** the [simply-cpp wiki](https://github.com/roelofrossouw/simply-cpp/wiki) has an [HTML to PDF guide](https://github.com/roelofrossouw/simply-cpp/wiki/HTML-to-PDF) and the [sc-litehtml reference](https://github.com/roelofrossouw/simply-cpp/wiki/Reference-sc-litehtml), plus [getting started](https://github.com/roelofrossouw/simply-cpp/wiki/Getting-Started) for the whole suite.

## Licence, and the engine

**sc-litehtml is Apache-2.0.** litehtml (BSD-3-Clause) and the gumbo HTML
parser it ships (Apache-2.0) are vendored in `third_party/litehtml`, a git
subtree of [litehtml/litehtml](https://github.com/litehtml/litehtml) (master;
only its engine: upstream's containers/, doc/, support/, tests/ and Visual Studio files
are removed, so drop them again after a subtree pull), and compiled into this module's libraries.
Two changes of ours are in it (marked "sc-litehtml:"): an image with an auto height under a fixed
`max-height` is as wide as it's shown (a wide logo in a table cell), and the options' CSS ranks
below an element's `style=""` but above the document's own stylesheets, as before upstream's
cascade scopes. Their headers stay out of the installed
ones: `sc::litehtml::html` is all a program sees, so another engine can take
litehtml's place behind it.

## Usage

```cmake
find_package(sc-litehtml CONFIG REQUIRED)

target_link_libraries(myapp PRIVATE sc::sc-litehtml-shared)
```

```cpp
#include <sc/litehtml/html.h>

sc::litehtml::html::options settings;
settings.css = "body { font-family: sans-serif }";        // after the defaults, before the page's own
settings.base_url = "/srv/site/index.html";               // relative links: a folder, file or http(s) URL
sc::litehtml::html page{"<h1>Invoice</h1><p>Due in <b>30</b> days.</p>", settings};

page.layout(800);                                         // 800 CSS px wide; returns the height
page.draw(pdf, sc::transform::scale(0.75));               // px to points, on any canvas
const sc::graphics::drawing picture = page.drawing();               // or as data: measure it, save it as SVG

for (const auto &link: page.select("a[href]"))            // CSS selectors, lists too ("h1, h2")
    std::cout << link.attribute("href").value_or("") << " at " << link.box() << '\n';
```

Lengths are CSS pixels, 96 to the inch (a point is 4/3 of one), from the
document's top-left corner, y down. Fonts are found and measured through
`sc::graphics::font` (fontconfig), as sc-pdflite and sc-mupdf draw them; a CSS font list
takes its first installed family, else its generic one. Stylesheets
(`<link>`, `@import`) and images come through `options.fetch`, by default from
data: URIs, local files and http(s) (sc-core's `sc::http::client`). Documents given the
same `options.images` (an `sc::litehtml::image_cache`) read each image once and draw
the same bitmap, which a PDF then holds once: for a header laid out on every page.
A long data: URI (256 characters or more) in `url(...)` or a `src` attribute is kept once
for the document, not copied into every element that uses it: a 340 kB background on 731
boxes peaked at 767 MB, now 90 MB. `element::attribute()` still gives the URI as written.

An image whose URL starts with `qr:` is a QR code of what follows (sc-qrencode), drawn as vector
shapes, written like a data: URI: `qr:[correction=L|M|Q|H][;margin=N][;base64],<data>`, e.g.
`<img src="qr:,https://example.com/pay/123" style="width: 30mm">`. Plain data is percent-decoded,
the margin is the quiet zone in modules (4 by default), and its natural size is 4 px a module. It
never reaches `options.fetch`; a malformed one throws `std::invalid_argument` from
`createFromString` naming the image.

With `options.builtin_fonts`, text is in PDF's built-in fonts: CSS families map to Helvetica
(Arial, `sans-serif`), Times (Times New Roman, `serif`) or Courier (Courier New, `monospace`), and
are measured with Adobe's metrics; draw on an `sc::pdflite::writer` with `builtin_fonts(true)`, which writes
them unembedded.

What's drawn: text with its weight, style and decoration (underline, overline,
line-through), backgrounds (colours, linear and radial gradients, images, repeated as CSS
says), borders (solid, double, dashed, dotted, inset and outset; rounded
corners), list markers, and clips (`overflow: hidden`, rounded too). Images
are PNG, JPEG (`sc::graphics::bitmap`) or SVG (drawn as shapes, staying vector). An inline
`<svg>` is an image too, as in browsers: sized by its width and height attributes or by CSS
(`width: 100%; height: auto` keeps its viewBox's proportions), drawn by the same SVG reader,
and its text in the page's font unless it names one. CSS `transform` (translate, rotate, scale,
skew, matrix) about its `transform-origin`: translations move the box as litehtml lays it out; any
other transform draws the element and all it holds through the matrix, as an inset (in a PDF, a form
placed with the matrix, its text turned and still text). Canvases that expand insets (sc-image's
raster) move and size text but don't turn its glyphs. Not yet:
conic gradients (drawn in their middle colour), groove and ridge
borders' two tones. Characters a font lacks come from a face that has them,
and emoji are drawn in colour (sc-graphics 5.4.0).

## Demo

`sc-litehtml-demo [--width PX] [-o FILE.svg] [FILE.html]` lays out a page
(its own invoice without FILE), saves it as SVG and lists what it found by
selector:

<!-- sc-example: examples/sc-litehtml-demo.cpp -->
```cpp
sc::litehtml::html::options settings;
settings.css = "body { font-family: sans-serif; margin: 16px }";
std::string text;
if (file) {
    const std::filesystem::path path = file->get<std::string>();
    text = sc::litehtml::html::default_fetch(path.string()).value_or("");
    settings.base_url = path.string(); // its images and stylesheets are next to it
} else {
    text = R"html(<h1 style="color: #2a6f97">An invoice</h1>
              <p>Thank you for your order. It is due in <b>30 days</b>; see <a href="https://example.com/terms">the terms</a>.</p>
              <table style="border-collapse: collapse; width: 100%">
                <tr style="background: #e8f1f8"><th align="left">Item</th><th align="right">Amount</th></tr>
                <tr><td style="border-top: 1px solid #999">Widgets</td><td align="right" style="border-top: 1px solid #999">120.00</td></tr>
                <tr><td style="border-top: 1px dashed #999">Gadgets</td><td align="right" style="border-top: 1px dashed #999">80.00</td></tr>
              </table>
              <ul><li>Bank transfer</li><li>Card</li></ul>
              <div style="border: 3px double #2a6f97; border-radius: 12px; padding: 8px; background: linear-gradient(to right, #fff, #e8f1f8)">Total: <b>200.00</b></div>)html";
}
sc::litehtml::html page{text, settings};
SC_SHOW(page.layout(args.as<double>("width")));       // the height, in px
auto picture = page.drawing();                          // what it draws, as data
SC_SHOW(picture.size());
picture.save_svg(args.as<std::string>("output"));
sc::console::note("saved " + args.as<std::string>("output"));

sc::console::heading("Elements by selector");
for (const auto &link: page.select("a[href]"))
    sc::console::note("link to " + link.attribute("href").value_or("") + " at " + sc::console::format(link.box()));
for (const auto &heading: page.select("h1, h2, h3")) sc::console::note(heading.name() + ": " + heading.text());
```
<!-- /sc-example -->

## Building locally

Run `bash scripts/install.sh` to configure, build, test, package and install.
It needs sc-core and sc-graphics (installed if missing).

Besides its unit tests, `test-upstream` draws pages from litehtml's own render tests
([litehtml-tests](https://github.com/litehtml/litehtml-tests), at the commit the vendored
litehtml pins, downloaded once into `~/.cache/simply-cpp`) and compares them with litehtml's
reference pictures, pixel by pixel. It checks the pages in `tests/upstream/pages.txt`: litehtml's
own pages and one page per CSS 2.1 and flexbox topic, 548 in all, to catch a major regression in
layout or drawing. Text in fonts other than Ahem is left out of the comparison, since the
references' text comes from pango. With `SC_UPSTREAM_ALL=1` it draws every page instead (3,805 of
5,755 match, as of 2026-10-19) and fails none; `SC_UPSTREAM_PASSING=<file>` writes the ones that
match, to choose pages from. Offline, it's skipped.

```bash
sudo curl -fsSL https://apt.roelof.co.za/setup.sh | bash
sudo apt -y install simply-cpp-litehtml-dev
```
