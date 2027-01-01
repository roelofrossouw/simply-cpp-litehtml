#pragma once

// litehtml's document_container on an sc::graphics::canvas: fonts through sc::graphics::font, text, backgrounds (colours,
// linear gradients, images), borders, list markers and clips as canvas calls. Not installed.

#include <sc/litehtml/html.h>

#include "inline_svg.h"

#include <litehtml.h>

#include <sc/graphics/bitmap.h>
#include <sc/graphics/standard_font.h>

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace sc::litehtml::detail {
    // A length in CSS px as litehtml's pixel type, which holds a float, and back.
    inline ::litehtml::pixel_t px(const double value) { return static_cast<float>(value); }
    inline double value(const ::litehtml::pixel_t length) { return static_cast<float>(length); }

    // An image a document uses: a PNG or JPEG, or an SVG read as a drawing; its size in px. The
    // drawing is shared by every place that shows it, so a PDF writes it once.
    struct picture {
        std::optional<sc::graphics::bitmap> raster;
        std::shared_ptr<const sc::graphics::drawing> vector;
        sc::size size;
    };

    // The images documents read, by resolved URL; nothing for one that didn't load.
    struct picture_store {
        std::map<std::string, std::optional<picture> > pictures;
        // Images that can't be made, by URL, and why: a qr: URI with too much data, say.
        std::map<std::string, std::string> problems;
        // Inline <svg> documents, by their XML: the URL their picture is kept under.
        std::map<std::string, std::string> inline_svgs;
        // Long data: URIs taken out of a document's HTML and CSS (container::shortened()), each kept once:
        // the page holds "sc-data:<n>" in their place, n their place in data_uris. litehtml copies an
        // image's URL into every element that uses it, so a 400 kB background on 700 boxes was 280 MB
        // a copy, and it kept several.
        std::map<std::string, std::size_t, std::less<> > data_uri_ids;
        std::vector<const std::string *> data_uris;
    };

    class container final : public ::litehtml::document_container {
    public:
        explicit container(html::options settings);

        // The canvas draw() paints on, while it does.
        sc::graphics::canvas *target = nullptr;
        double layout_width = 0;
        std::string caption;
        // The document's inline <svg> elements, taken out of its HTML (take_svg()).
        std::vector<svg_source> inline_svgs;

        [[nodiscard]] const html::options &settings() const { return settings_; }
        // The first image this document needs and can't have (a qr: URI's data too long), as an
        // error's message; empty when there's none.
        [[nodiscard]] const std::string &problem() const { return problem_; }
        // text (HTML or CSS) with each long data: URI in url(...) or a src attribute replaced by a short
        // "sc-data:<n>" URL, which load_image() reads as the URI. Shorter ones are left as they are.
        [[nodiscard]] std::string shortened(std::string_view text);
        // url as the page gave it: the data: URI a short URL from shortened() stands for, else url.
        [[nodiscard]] std::string original(std::string_view url) const;

        // The settings' viewport height, or an A-series page's proportions.
        // The image id of an inline <svg>'s picture, read the first time.
        [[nodiscard]] ::litehtml::uint_ptr inline_picture(const std::string &xml);

        // A font's family and size in px, for what an inline <svg> inherits.
        [[nodiscard]] std::pair<std::string, double> font_of(::litehtml::uint_ptr font) const;

        [[nodiscard]] double viewport_height() const { return settings_.viewport_height.value_or(layout_width * 1.414); }

        ::litehtml::uint_ptr create_font(const ::litehtml::font_description &description, const ::litehtml::document *doc,
                                       ::litehtml::font_metrics *metrics) override;

        void delete_font(::litehtml::uint_ptr font) override;

        ::litehtml::pixel_t text_width(const char *text, ::litehtml::uint_ptr font) override;

        void draw_text(::litehtml::uint_ptr hdc, const char *text, ::litehtml::uint_ptr font, ::litehtml::web_color colour, const ::litehtml::position &pos,
                       const ::litehtml::clipping *clip) override;

        ::litehtml::pixel_t pt_to_px(float pt) const override;

        ::litehtml::pixel_t get_default_font_size() const override;

        const char *get_default_font_name() const override;

        void draw_list_marker(::litehtml::uint_ptr hdc, const ::litehtml::list_marker &marker, const ::litehtml::clipping *clip) override;

        ::litehtml::uint_ptr load_image(const std::string &src, const std::string &baseurl, bool redraw_on_ready) override;

        void get_image_size(::litehtml::uint_ptr image, ::litehtml::size &size) override;

        void draw_image(::litehtml::uint_ptr hdc, const ::litehtml::background_layer &layer, ::litehtml::uint_ptr image, const ::litehtml::clipping *clip) override;

        void draw_solid_fill(::litehtml::uint_ptr hdc, const ::litehtml::background_layer &layer, const ::litehtml::web_color &colour,
                             const ::litehtml::clipping *clip) override;

        void draw_linear_gradient(::litehtml::uint_ptr hdc, const ::litehtml::background_layer &layer,
                                  const ::litehtml::background_layer::linear_gradient &gradient, const ::litehtml::clipping *clip) override;

        void draw_radial_gradient(::litehtml::uint_ptr hdc, const ::litehtml::background_layer &layer,
                                  const ::litehtml::background_layer::radial_gradient &gradient, const ::litehtml::clipping *clip) override;

        void draw_conic_gradient(::litehtml::uint_ptr hdc, const ::litehtml::background_layer &layer,
                                 const ::litehtml::background_layer::conic_gradient &gradient, const ::litehtml::clipping *clip) override;

        void push_transform(::litehtml::uint_ptr hdc, const ::litehtml::transform_matrix &matrix, const ::litehtml::clipping *outer) override;
        void pop_transform(::litehtml::uint_ptr hdc) override;
        void draw_borders(::litehtml::uint_ptr hdc, const ::litehtml::borders &borders, const ::litehtml::position &draw_pos, bool root,
                          const ::litehtml::clipping *clip) override;

        // A one-line <select>'s chevron and a checked checkbox's tick, as lines in the colour.
        void draw_combobox_marker(::litehtml::uint_ptr hdc, const ::litehtml::position &pos, const ::litehtml::web_color &colour,
                                  const ::litehtml::clipping *clip) override;

        void draw_checkbox_marker(::litehtml::uint_ptr hdc, const ::litehtml::position &pos, const ::litehtml::web_color &colour,
                                  const ::litehtml::clipping *clip) override;

        void set_caption(const char *text) override;

        void set_base_url(const char *base_url) override;

        void link(const std::shared_ptr<::litehtml::document> &doc, const ::litehtml::element::ptr &el) override;

        void on_anchor_click(const char *url, const ::litehtml::element::ptr &el) override;

        void on_mouse_event(const ::litehtml::element::ptr &el, ::litehtml::mouse_event event) override;

        void set_cursor(const char *cursor) override;

        void transform_text(std::string &text, ::litehtml::text_transform tt) override;

        void import_css(std::string &text, const std::string &url, std::string &baseurl) override;

        void get_viewport(::litehtml::position &viewport) const override;

        ::litehtml::element::ptr create_element(const char *tag_name, const ::litehtml::string_map &attributes,
                                              const std::shared_ptr<::litehtml::document> &doc) override;

        void get_media_features(::litehtml::media_features &media) const override;

        void get_language(std::string &language, std::string &culture) const override;

    private:
        // Hashes a std::string and a std::string_view alike, to look text up without a copy.
        struct text_hash {
            using is_transparent = void;
            std::size_t operator()(const std::string_view text) const noexcept { return std::hash<std::string_view>{}(text); }
        };

        struct font_entry {
            sc::graphics::font font;
            std::optional<sc::graphics::standard_font> standard; // with builtin_fonts: the built-in font it is
            int decoration = 0; // ::litehtml::text_decoration_line flags
            ::litehtml::web_color decoration_colour;
            double ascent = 0, descent = 0, x_height = 0;
            // Widths measured, by text: a document repeats its words, and measuring them in the
            // font (its fallback faces' runs) was a good part of reading a long one.
            std::unordered_map<std::string, ::litehtml::pixel_t, text_hash, std::equal_to<>> widths;
        };

        html::options settings_;
        std::string base_url_; // a <base href>, else the settings'
        std::vector<std::optional<font_entry> > fonts_; // a font's handle is its index + 1
        std::shared_ptr<picture_store> pictures_; // the settings' image cache's, or the document's own
        std::vector<std::string> images_; // an image's id is its index + 1, its resolved URL here
        std::map<std::string, ::litehtml::uint_ptr> image_ids_;
        std::string problem_;

        [[nodiscard]] std::string resolved(const char *src, const char *baseurl) const;
        static picture qr_picture(std::string_view url);

        [[nodiscard]] const picture *find(const std::string &url) const;
        [[nodiscard]] const picture *find(::litehtml::uint_ptr image) const;
        // The id litehtml knows a resolved URL's image by.
        ::litehtml::uint_ptr image_id(const std::string &url);
        // The data: URI a short URL from shortened() stands for; nothing for any other URL.
        [[nodiscard]] const std::string *data_uri(std::string_view url) const;

        [[nodiscard]] static double standard_width(const font_entry &entry, std::string_view text);

        // An element under a transform other than translations: what it draws, recorded apart and
        // placed through the matrix when it's done (in a PDF a form, its text turned with it).
        struct turned {
            sc::transform placement;
            const ::litehtml::clipping *outer = nullptr; // clips from here out go outside the transform
            std::shared_ptr<sc::graphics::drawing> picture;
        };
        std::vector<turned> turned_;

        // Where draw calls paint: the innermost transformed element's drawing, or the canvas.
        [[nodiscard]] sc::graphics::canvas &canvas_of(::litehtml::uint_ptr hdc) {
            return turned_.empty() ? *reinterpret_cast<sc::graphics::canvas *>(hdc) : *turned_.back().picture;
        }
        // Where a draw call's clip chain stops: clips past it are outside the innermost transform.
        [[nodiscard]] const ::litehtml::clipping *outer_clip() const { return turned_.empty() ? nullptr : turned_.back().outer; }
    };
}
