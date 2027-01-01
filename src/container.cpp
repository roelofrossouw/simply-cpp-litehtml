#include "container.h"

#include <litehtml/el_image.h>
#include <litehtml/render_item.h>

#include <sc/core/base64.h>
#include <sc/core/core.h>
#include <sc/graphics/paint.h>
#include <sc/geometry/path.h>
#include <sc/qrencode/qrencode.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace sc::litehtml::detail {
    namespace {
        sc::color colour_of(const ::litehtml::web_color &c) { return {c.red / 255.0, c.green / 255.0, c.blue / 255.0, c.alpha / 255.0}; }

        rect rect_of(const ::litehtml::position &p) { return {p.x, p.y, p.width, p.height}; }

        // The horizontal and vertical radius of each corner, from the top left, clockwise.
        using radii = std::array<std::pair<double, double>, 4>;

        radii radii_of(const ::litehtml::border_radiuses &r) {
            return {{{r.top_left_x, r.top_left_y}, {r.top_right_x, r.top_right_y}, {r.bottom_right_x, r.bottom_right_y}, {r.bottom_left_x, r.bottom_left_y}}};
        }

        bool rounded(const radii &corners) {
            return std::ranges::any_of(corners, [](const auto &corner) { return corner.first > 0 && corner.second > 0; });
        }

        // A box with elliptical corners (each scaled down, as CSS does, when two would overlap),
        // clockwise from the top left when forward, anticlockwise when not; nonzero fills of an
        // outer box and an inner one the other way make a ring.
        path box_path(const rect &box, radii corners, const bool forward = true) {
            if (box.width() <= 0 || box.height() <= 0) return {};
            double scale = 1;
            const auto fit = [&](const double a, const double b, const double length) {
                if (a + b > length && a + b > 0) scale = std::min(scale, length / (a + b));
            };
            fit(corners[0].first, corners[1].first, box.width());
            fit(corners[3].first, corners[2].first, box.width());
            fit(corners[0].second, corners[3].second, box.height());
            fit(corners[1].second, corners[2].second, box.height());
            for (auto &[x, y]: corners) {
                x = std::max(0.0, x * scale);
                y = std::max(0.0, y * scale);
                if (x == 0 || y == 0) x = y = 0;
            }
            constexpr double k = quarter_circle;
            const double l = box.left(), t = box.top(), r = box.right(), b = box.bottom();
            const auto &[tlx, tly] = corners[0];
            const auto &[trx, try_] = corners[1];
            const auto &[brx, bry] = corners[2];
            const auto &[blx, bly] = corners[3];
            path out;
            if (forward) {
                out.move_to({l + tlx, t}).line_to({r - trx, t});
                if (trx > 0) out.cubic_to({r - trx * (1 - k), t}, {r, t + try_ * (1 - k)}, {r, t + try_});
                out.line_to({r, b - bry});
                if (brx > 0) out.cubic_to({r, b - bry * (1 - k)}, {r - brx * (1 - k), b}, {r - brx, b});
                out.line_to({l + blx, b});
                if (blx > 0) out.cubic_to({l + blx * (1 - k), b}, {l, b - bly * (1 - k)}, {l, b - bly});
                out.line_to({l, t + tly});
                if (tlx > 0) out.cubic_to({l, t + tly * (1 - k)}, {l + tlx * (1 - k), t}, {l + tlx, t});
            } else {
                out.move_to({l + tlx, t});
                if (tlx > 0) out.cubic_to({l + tlx * (1 - k), t}, {l, t + tly * (1 - k)}, {l, t + tly});
                out.line_to({l, b - bly});
                if (blx > 0) out.cubic_to({l, b - bly * (1 - k)}, {l + blx * (1 - k), b}, {l + blx, b});
                out.line_to({r - brx, b});
                if (brx > 0) out.cubic_to({r - brx * (1 - k), b}, {r, b - bry * (1 - k)}, {r, b - bry});
                out.line_to({r, t + try_});
                if (trx > 0) out.cubic_to({r, t + try_ * (1 - k)}, {r - trx * (1 - k), t}, {r - trx, t});
                out.line_to({l + tlx, t});
            }
            return out.close();
        }

        path rect_path(const rect &box) { return box_path(box, {}); }

        // The inside of a box, widths (left, top, right, bottom) in from its edges.
        rect inset(const rect &box, const std::array<double, 4> &widths) {
            return {box.left() + widths[0], box.top() + widths[1], std::max(0.0, box.width() - widths[0] - widths[2]),
                    std::max(0.0, box.height() - widths[1] - widths[3])};
        }

        // The corners' radii widths in, as an inner edge's are.
        radii inset(radii corners, const std::array<double, 4> &widths) {
            const double left = widths[0], top = widths[1], right = widths[2], bottom = widths[3];
            corners[0] = {corners[0].first - left, corners[0].second - top};
            corners[1] = {corners[1].first - right, corners[1].second - top};
            corners[2] = {corners[2].first - right, corners[2].second - bottom};
            corners[3] = {corners[3].first - left, corners[3].second - bottom};
            return corners;
        }

        struct family {
            std::string name, lower;
        };

        // A family list ("Roboto, 'Helvetica Neue', sans-serif") as its names, unquoted.
        std::vector<family> families(const std::string &list) {
            std::vector<family> out;
            std::size_t start = 0;
            while (start <= list.size()) {
                auto end = list.find(',', start);
                if (end == std::string::npos) end = list.size();
                const std::string name = list.substr(start, end - start);
                start = end + 1;
                const auto first = name.find_first_not_of(" \t\"'"), last = name.find_last_not_of(" \t\"'");
                if (first == std::string::npos) continue;
                auto trimmed = name.substr(first, last - first + 1);
                auto lower = sc::lowercase(trimmed);
                out.push_back({std::move(trimmed), std::move(lower)});
            }
            return out;
        }

        // The first installed family in a list, or a generic one, or fallback.
        std::string family_of(const std::string &list, const std::string &fallback) {
            std::string generic;
            for (const auto &[name, lower]: families(list)) {
                if (lower == "serif" || lower == "sans-serif" || lower == "monospace" || lower == "cursive" || lower == "fantasy") {
                    if (generic.empty()) generic = lower;
                    continue;
                }
                if (lower == "system-ui" || lower == "-apple-system" || lower == "ui-sans-serif") {
                    if (generic.empty()) generic = "sans-serif";
                    continue;
                }
                if (sc::graphics::font{name}.available()) return name;
            }
            return generic.empty() ? fallback : generic;
        }

        // With built-in fonts: a family list as Helvetica, Times or Courier, or a family of its own
        // that's installed (embedded then); Helvetica when nothing in it is either.
        std::string builtin_family_of(const std::string &list) {
            static const std::map<std::string, std::string> builtin{
                {"helvetica", "Helvetica"}, {"arial", "Helvetica"}, {"liberation sans", "Helvetica"}, {"arimo", "Helvetica"},
                {"nimbus sans", "Helvetica"}, {"sans-serif", "Helvetica"}, {"system-ui", "Helvetica"}, {"-apple-system", "Helvetica"},
                {"ui-sans-serif", "Helvetica"}, {"cursive", "Helvetica"}, {"fantasy", "Helvetica"},
                {"times", "Times"}, {"times new roman", "Times"}, {"times-roman", "Times"}, {"liberation serif", "Times"},
                {"tinos", "Times"}, {"nimbus roman", "Times"}, {"serif", "Times"}, {"ui-serif", "Times"},
                {"courier", "Courier"}, {"courier new", "Courier"}, {"liberation mono", "Courier"}, {"cousine", "Courier"},
                {"nimbus mono ps", "Courier"}, {"monospace", "Courier"}, {"ui-monospace", "Courier"}};
            for (const auto &[name, lower]: families(list)) {
                if (const auto found = builtin.find(lower); found != builtin.end()) return found->second;
                if (sc::graphics::font{name}.available()) return name;
            }
            return "Helvetica";
        }

        // Pushes and pops a canvas clip around what's drawn while it lives.
        class clip_scope {
        public:
            clip_scope(sc::graphics::canvas &canvas, const path &shape) : canvas_(canvas), on_(!shape.empty()) {
                if (on_) canvas_.push_clip(shape);
            }

            ~clip_scope() {
                if (on_) canvas_.pop_clip();
            }

            clip_scope(const clip_scope &) = delete;
            clip_scope &operator=(const clip_scope &) = delete;

        private:
            sc::graphics::canvas &canvas_;
            bool on_;
        };

        // A clip litehtml passes: its box (unbounded across an axis it doesn't clip, as overflow-x
        // alone does), its corners rounded when it clips both ways.
        path clip_path(const ::litehtml::clipping &clip) {
            constexpr double far = 1e7;
            rect box = rect_of(clip.pos());
            if (!clip.clips_x()) box = {-far, box.top(), 2 * far, box.height()};
            if (!clip.clips_y()) box = {box.left(), -far, box.width(), 2 * far};
            return box_path(box, clip.clips_x() && clip.clips_y() ? radii_of(clip.radius()) : radii{});
        }

        // Pushes the clips a draw call comes with (overflow, rounded corners), outermost first, and
        // pops them when it goes. An empty box is pushed too: it hides what's drawn.
        class clip_chain {
        public:
            // Up to stop (exclusive), where clips are another canvas's: a transformed element's outside.
            clip_chain(sc::graphics::canvas &canvas, const ::litehtml::clipping *clip, const ::litehtml::clipping *stop = nullptr) : canvas_(canvas) {
                std::vector<const ::litehtml::clipping *> nodes;
                bool past = false;
                ::litehtml::clipping::apply(clip, [&](const ::litehtml::clipping &node) {
                    if (&node == stop) past = true;
                    if (!past) nodes.push_back(&node);
                });
                for (auto node = nodes.rbegin(); node != nodes.rend(); ++node) {
                    canvas_.push_clip(clip_path(**node));
                    ++pushed_;
                }
            }

            ~clip_chain() {
                for (; pushed_ > 0; --pushed_) canvas_.pop_clip();
            }

            clip_chain(const clip_chain &) = delete;
            clip_chain &operator=(const clip_chain &) = delete;

        private:
            sc::graphics::canvas &canvas_;
            int pushed_ = 0;
        };

        // Where a background shows: its clip box within its border box.
        rect visible_of(const ::litehtml::background_layer &layer) { return rect_of(layer.clip_box).intersect(rect_of(layer.border_box)); }

        bool inside(const rect &box, const rect &area) {
            return box.left() >= area.left() - 1e-6 && box.top() >= area.top() - 1e-6 && box.right() <= area.right() + 1e-6 && box.bottom() <= area.bottom() + 1e-6;
        }

        // Where a background's tiles go: its origin box, repeated as it says, those that show.
        std::vector<rect> tiles(const ::litehtml::background_layer &layer) {
            const rect origin = rect_of(layer.origin_box), visible = visible_of(layer);
            if (origin.width() <= 0 || origin.height() <= 0 || visible.width() <= 0 || visible.height() <= 0) return {};
            const bool across = layer.repeat == ::litehtml::background_repeat_repeat || layer.repeat == ::litehtml::background_repeat_repeat_x;
            const bool down = layer.repeat == ::litehtml::background_repeat_repeat || layer.repeat == ::litehtml::background_repeat_repeat_y;
            double x0 = origin.left(), y0 = origin.top(), x1 = origin.right(), y1 = origin.bottom();
            if (across) {
                x0 -= std::ceil((x0 - visible.left()) / origin.width() - 1e-9) * origin.width();
                x1 = visible.right();
            }
            if (down) {
                y0 -= std::ceil((y0 - visible.top()) / origin.height() - 1e-9) * origin.height();
                y1 = visible.bottom();
            }
            std::vector<rect> out;
            for (double y = y0; y < y1 - 1e-6; y += origin.height())
                for (double x = x0; x < x1 - 1e-6; x += origin.width()) {
                    const rect tile{x, y, origin.width(), origin.height()};
                    if (tile.right() > visible.left() && tile.left() < visible.right() && tile.bottom() > visible.top() && tile.top() < visible.bottom())
                        out.push_back(tile);
                }
            return out;
        }

        // The one clip a background needs: its rounded border box, or else where it shows when a
        // tile reaches past it.
        path background_clip(const ::litehtml::background_layer &layer, const std::vector<rect> &placed) {
            const radii corners = radii_of(layer.border_radius);
            if (rounded(corners)) return box_path(rect_of(layer.border_box), corners);
            const rect visible = visible_of(layer);
            if (std::ranges::all_of(placed, [&](const rect &tile) { return inside(tile, visible); })) return {};
            return rect_path(visible);
        }

        bool is_svg(const std::string &bytes) {
            const auto start = bytes.find_first_not_of(" \t\r\n\xEF\xBB\xBF");
            if (start == std::string::npos) return false;
            const auto head = std::string_view{bytes}.substr(start, 512);
            return head.starts_with("<svg") || ((head.starts_with("<?xml") || head.starts_with("<!")) && head.find("<svg") != std::string_view::npos);
        }

        void draw_picture(sc::graphics::canvas &canvas, const picture &image, const rect &at) {
            if (image.raster) canvas.draw(*image.raster, at);
            else canvas.draw(image.vector, at); // by reference
        }
    }

    // qr:[settings][;base64],data, as a data: URI is written: the data's QR code as a drawing, 4 px
    // a module. Settings: correction=L, M (the default), Q or H (or low ... high) and margin=N, the
    // quiet zone in modules (4 by default). Without a comma, everything after "qr:" is the data.
    // Throws std::invalid_argument for a setting it doesn't know, std::length_error for data too
    // long for a QR code, std::runtime_error for base64 that isn't.
    picture container::qr_picture(const std::string_view url) {
        auto rest = url.substr(3);
        std::string_view header;
        if (const auto comma = rest.find(','); comma != std::string_view::npos) {
            header = rest.substr(0, comma);
            rest = rest.substr(comma + 1);
        }
        auto level = sc::qrencode::correction::medium;
        int margin = 4;
        bool base64 = false;
        std::size_t start = 0;
        while (start <= header.size()) {
            auto end = header.find(';', start);
            if (end == std::string_view::npos) end = header.size();
            auto setting = std::string{header.substr(start, end - start)};
            start = end + 1;
            std::ranges::transform(setting, setting.begin(), [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (setting.empty()) continue;
            if (setting == "base64") {
                base64 = true;
            } else if (setting.starts_with("correction=")) {
                static const std::map<std::string, sc::qrencode::correction> levels{
                        {"l", sc::qrencode::correction::low},          {"low", sc::qrencode::correction::low},     {"m", sc::qrencode::correction::medium},
                        {"medium", sc::qrencode::correction::medium}, {"q", sc::qrencode::correction::quartile}, {"quartile", sc::qrencode::correction::quartile},
                        {"h", sc::qrencode::correction::high},        {"high", sc::qrencode::correction::high}};
                const auto found = levels.find(setting.substr(11));
                if (found == levels.end()) throw std::invalid_argument("correction is L, M, Q or H");
                level = found->second;
            } else if (setting.starts_with("margin=")) {
                const auto text = setting.substr(7);
                const auto [end_of, error] = std::from_chars(text.data(), text.data() + text.size(), margin);
                if (error != std::errc{} || end_of != text.data() + text.size() || margin < 0 || margin > 100)
                    throw std::invalid_argument("margin is 0 to 100 modules");
            } else {
                throw std::invalid_argument("unknown setting '" + setting + "' (correction, margin, base64)");
            }
        }
        std::string data;
        if (base64) {
            data = sc::base64::decode(rest);
        } else { // percent-decoded, as a URL's text
            for (std::size_t i = 0; i < rest.size(); ++i) {
                const auto hex = [](const char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; };
                if (rest[i] == '%' && i + 2 < rest.size() && hex(rest[i + 1]) && hex(rest[i + 2])) {
                    data += static_cast<char>(std::stoi(std::string{rest.substr(i + 1, 2)}, nullptr, 16));
                    i += 2;
                } else {
                    data += rest[i];
                }
            }
        }
        if (data.empty()) throw std::invalid_argument("no data to encode");
        const auto code = data.find('\0') == std::string::npos ? sc::qrencode::code{data, level} : sc::qrencode::code::binary(data, level);
        auto drawing = sc::graphics::drawing::from_svg(code.svg(std::nullopt, margin));
        const double side = 4.0 * (code.size() + 2 * margin);
        return picture{std::nullopt, std::make_shared<const sc::graphics::drawing>(std::move(drawing)), sc::size{side, side}};
    }

    container::container(html::options settings)
        : settings_(std::move(settings)), base_url_(settings_.base_url),
          pictures_(settings_.images ? settings_.images->store_ : std::make_shared<picture_store>()) {
        if (!settings_.fetch) settings_.fetch = html::default_fetch;
    }

    std::string container::resolved(const char *src, const char *baseurl) const {
        const std::string base = baseurl && *baseurl ? std::string{baseurl} : base_url_;
        // A file on this machine's disk, as server-side code gives them ("/var/www/logo.png"): read
        // from there even under a web base, which would make it a page on that site.
        const std::string path{src ? src : ""};
        if (path.starts_with('/') && !path.starts_with("//") && (base.starts_with("http://") || base.starts_with("https://"))) {
            std::error_code ignored;
            if (std::filesystem::is_regular_file(path, ignored)) return path;
        }
        return html::resolve(path, base);
    }

    const picture *container::find(const std::string &url) const {
        const auto found = pictures_->pictures.find(url);
        return found != pictures_->pictures.end() && found->second ? &*found->second : nullptr;
    }

    const picture *container::find(const ::litehtml::uint_ptr image) const {
        return image > 0 && image <= images_.size() ? find(images_[image - 1]) : nullptr;
    }

    ::litehtml::uint_ptr container::image_id(const std::string &url) {
        auto &id = image_ids_[url];
        if (id == 0) {
            images_.push_back(url);
            id = images_.size();
        }
        return id;
    }


    ::litehtml::uint_ptr container::create_font(const ::litehtml::font_description &description, const ::litehtml::document *, ::litehtml::font_metrics *metrics) {
        font_entry entry;
        const auto family = settings_.builtin_fonts ? builtin_family_of(description.family) : family_of(description.family, settings_.font.family);
        entry.font = sc::graphics::font{family, description.size, description.weight, description.style == ::litehtml::font_style_italic};
        if (settings_.builtin_fonts) entry.standard = sc::graphics::standard_font::of(entry.font);
        entry.decoration = description.decoration_line;
        entry.decoration_colour = description.decoration_color;
        const auto &font = entry.font;
        const double size = font.size;
        // Estimated from the size when no font is installed at all.
        entry.ascent = font.ascender() > 0 ? font.ascender() : size * 0.8;
        entry.descent = font.ascender() > 0 ? font.descender() : size * 0.2;
        entry.x_height = font.x_height() > 0 ? font.x_height() : size * 0.5;
        if (entry.standard) { // Adobe's metrics, whatever is installed
            entry.ascent = entry.standard->ascender(size);
            entry.descent = entry.standard->descender(size);
            entry.x_height = entry.standard->x_height(size);
        }
        if (metrics) {
            metrics->font_size = px(size);
            metrics->ascent = px(entry.ascent);
            metrics->descent = px(entry.descent);
            // A built-in font's normal line height is 1.15 of its size, as browsers give Arial,
            // Times New Roman and Courier New (the same metrics).
            const double line = entry.standard ? size * 1.15 : font.line_height();
            metrics->height = px(line > 0 ? std::max(line, entry.ascent + entry.descent) : entry.ascent + entry.descent);
            metrics->x_height = px(entry.x_height);
            const double zero = entry.standard ? entry.standard->width("0", size) : font.width("0");
            metrics->ch_width = px(zero > 0 ? zero : size * 0.5);
            metrics->draw_spaces = false; // words are placed one by one; spaces only move them
            metrics->sub_shift = px(size / 5);
            metrics->super_shift = px(size / 3);
        }
        fonts_.emplace_back(std::move(entry));
        return static_cast<::litehtml::uint_ptr>(fonts_.size());
    }

    // A built-in font's width: Adobe's for what Windows-1252 has, the installed font's for the rest
    // (embedded when drawn, as sc::pdflite::writer does).
    double container::standard_width(const font_entry &entry, const std::string_view text) {
        double width = 0;
        std::string other;
        for (std::size_t i = 0; i < text.size();) {
            const auto first = static_cast<unsigned char>(text[i]);
            const std::size_t length = first < 0x80 ? 1 : (first >> 5) == 6 ? 2 : (first >> 4) == 14 ? 3 : (first >> 3) == 30 ? 4 : 1;
            char32_t code = length == 1 ? first : first & (0x7F >> length);
            for (std::size_t k = 1; k < length && i + k < text.size(); ++k) code = (code << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3F);
            if (sc::graphics::standard_font::encode(code)) width += entry.standard->width(text.substr(i, length), entry.font.size);
            else other.append(text.substr(i, length));
            i += length;
        }
        if (!other.empty()) width += entry.font.width(other);
        return width;
    }

    void container::delete_font(const ::litehtml::uint_ptr font) {
        if (font > 0 && font <= fonts_.size()) fonts_[font - 1].reset();
    }

    ::litehtml::pixel_t container::text_width(const char *text, const ::litehtml::uint_ptr font) {
        if (font == 0 || font > fonts_.size() || !fonts_[font - 1] || !text || !*text) return 0;
        auto &entry = *fonts_[font - 1];
        const std::string_view words{text};
        if (const auto found = entry.widths.find(words); found != entry.widths.end()) return found->second;
        ::litehtml::pixel_t width;
        if (entry.standard) {
            width = px(standard_width(entry, words));
        } else {
            const double measured = entry.font.width(text);
            width = px(measured > 0 ? measured : words.size() * entry.font.size * 0.5);
        }
        entry.widths.emplace(words, width);
        return width;
    }

    void container::draw_text(const ::litehtml::uint_ptr hdc, const char *text, const ::litehtml::uint_ptr font, const ::litehtml::web_color colour,
                              const ::litehtml::position &pos, const ::litehtml::clipping *clip) {
        if (font == 0 || font > fonts_.size() || !fonts_[font - 1] || !text) return;
        auto &canvas = canvas_of(hdc);
        clip_chain clipped{canvas, clip, outer_clip()};
        const auto &entry = *fonts_[font - 1];
        const double baseline = value(pos.y + pos.height) - entry.descent;
        canvas.draw(sc::graphics::text{text, {pos.x, baseline}, entry.font}, colour_of(colour));
        if (entry.decoration == ::litehtml::text_decoration_line_none) return;
        const double thickness = std::max(1.0, entry.font.size / 14);
        const double width = text_width(text, font);
        const auto line_colour = entry.decoration_colour == ::litehtml::web_color::current_color ? colour : entry.decoration_colour;
        const auto line_at = [&](const double middle) {
            canvas.draw(rect{pos.x, middle - thickness / 2, width, thickness}, sc::graphics::appearance::filled(colour_of(line_colour)));
        };
        if (entry.decoration & ::litehtml::text_decoration_line_underline) line_at(baseline + std::max(thickness, entry.descent / 2));
        if (entry.decoration & ::litehtml::text_decoration_line_line_through) line_at(baseline - entry.x_height / 2);
        if (entry.decoration & ::litehtml::text_decoration_line_overline) line_at(baseline - entry.ascent);
    }

    ::litehtml::pixel_t container::pt_to_px(const float pt) const { return pt * 96.0f / 72.0f; }

    ::litehtml::pixel_t container::get_default_font_size() const { return px(settings_.font.size); }

    const char *container::get_default_font_name() const { return settings_.font.family.c_str(); }

    void container::transform_text(std::string &text, const ::litehtml::text_transform tt) {
        // ASCII letters only: others stay as written.
        bool start = true;
        for (auto &c: text) {
            const auto u = static_cast<unsigned char>(c);
            if (tt == ::litehtml::text_transform_uppercase) c = static_cast<char>(std::toupper(u));
            else if (tt == ::litehtml::text_transform_lowercase) c = static_cast<char>(std::tolower(u));
            else if (tt == ::litehtml::text_transform_capitalize && start) c = static_cast<char>(std::toupper(u));
            start = std::isspace(u) != 0;
        }
    }


    namespace {
        constexpr std::string_view data_token = "sc-data:";

        bool same_letters(const std::string_view text, const std::string_view lower) {
            return text.size() == lower.size() && std::ranges::equal(text, lower, [](const unsigned char a, const unsigned char b) { return std::tolower(a) == b; });
        }

        std::size_t find_data(const std::string_view text, std::size_t from) {
            for (; from + 5 <= text.size(); ++from)
                if (same_letters(text.substr(from, 5), "data:")) return from;
            return std::string_view::npos;
        }
    }

    std::string container::shortened(const std::string_view text) {
        // Shorter ones cost little to copy, and a page's own small icons stay readable in its HTML.
        constexpr std::size_t shortest = 256;
        const auto space = [](const char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; };
        std::string out;
        std::size_t copied = 0;
        for (auto at = find_data(text, 0); at != std::string_view::npos; at = find_data(text, at)) {
            // What comes before it: url( or src=, maybe a quote and spaces between.
            auto before = at;
            while (before > 0 && space(text[before - 1])) --before;
            char quote = 0;
            if (before > 0 && (text[before - 1] == '"' || text[before - 1] == '\'')) {
                quote = text[--before];
                while (before > 0 && space(text[before - 1])) --before;
            }
            const bool in_url = before >= 4 && same_letters(text.substr(before - 4, 4), "url(");
            bool in_src = false;
            if (!in_url && before > 0 && text[before - 1] == '=') {
                auto name = before - 1;
                while (name > 0 && space(text[name - 1])) --name;
                in_src = name >= 3 && same_letters(text.substr(name - 3, 3), "src") && (name == 3 || space(text[name - 4]));
            }
            std::size_t end = std::string_view::npos;
            if (in_url || in_src) {
                if (quote) end = text.find(quote, at);
                else
                    end = static_cast<std::size_t>(std::find_if(text.begin() + at, text.end(), [&](const char c) { return space(c) || c == (in_url ? ')' : '>'); }) - text.begin());
            }
            // Left alone: not an image's URL, too short, or with escapes or entities litehtml would read.
            if (end == std::string_view::npos || end > text.size() || end - at < shortest ||
                text.substr(at, end - at).find_first_of("\\&") != std::string_view::npos) {
                at += 5;
                continue;
            }
            const auto uri = text.substr(at, end - at);
            auto found = pictures_->data_uri_ids.find(uri);
            if (found == pictures_->data_uri_ids.end()) {
                found = pictures_->data_uri_ids.emplace(std::string{uri}, pictures_->data_uris.size()).first;
                pictures_->data_uris.push_back(&found->first);
            }
            if (out.empty()) out.reserve(text.size() / 2);
            out.append(text.substr(copied, at - copied)).append(data_token).append(std::to_string(found->second));
            copied = at = end;
        }
        if (copied == 0) return std::string{text};
        out.append(text.substr(copied));
        return out;
    }

    const std::string *container::data_uri(const std::string_view url) const {
        if (!url.starts_with(data_token)) return nullptr;
        std::size_t n = 0;
        const auto digits = url.substr(data_token.size());
        const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), n);
        return error == std::errc{} && end == digits.data() + digits.size() && n < pictures_->data_uris.size() ? pictures_->data_uris[n] : nullptr;
    }

    std::string container::original(const std::string_view url) const {
        const auto *data = data_uri(url);
        return data ? *data : std::string{url};
    }

    ::litehtml::uint_ptr container::load_image(const std::string &src, const std::string &baseurl, bool) {
        const auto url = resolved(src.c_str(), baseurl.c_str());
        if (url.empty()) return 0;
        // A data: URI shortened() took out: read as itself, kept under the short URL.
        const auto *data = data_uri(url);
        const std::string &source = data ? *data : url;
        const auto id = image_id(url);
        if (const auto known = pictures_->problems.find(url); known != pictures_->problems.end()) {
            if (problem_.empty()) problem_ = known->second;
            return id;
        }
        if (pictures_->pictures.contains(url)) return id;
        auto &slot = pictures_->pictures[url];
        if (url.starts_with("qr:")) { // made here, whatever fetches the rest
            try {
                slot = qr_picture(url);
            } catch (const std::exception &failure) {
                const auto shown = source.size() > 60 ? source.substr(0, 57) + "..." : source;
                pictures_->problems[url] = "sc::litehtml::html: image " + shown + ": " + failure.what();
                if (problem_.empty()) problem_ = pictures_->problems[url];
            }
            return id;
        }
        const auto bytes = settings_.fetch(source);
        if (!bytes || bytes->empty()) return id;
        try {
            if (sc::graphics::bitmap::recognised(*bytes)) {
                sc::graphics::bitmap raster{*bytes};
                slot = picture{raster, nullptr, raster.size()};
            } else if (is_svg(*bytes)) {
                auto vector = sc::graphics::drawing::from_svg(*bytes);
                const auto page = vector.page().area() > 0 ? vector.page() : sc::size{vector.bounds().right(), vector.bounds().bottom()};
                slot = picture{std::nullopt, std::make_shared<const sc::graphics::drawing>(std::move(vector)), page};
            }
        } catch (const std::runtime_error &) {
            // Not an image we can read: left out, as a browser shows nothing for it.
        }
        return id;
    }

    void container::get_image_size(const ::litehtml::uint_ptr image, ::litehtml::size &size) {
        const auto *found = find(image);
        size.width = found ? px(found->size.width()) : px(0);
        size.height = found ? px(found->size.height()) : px(0);
    }

    void container::draw_image(const ::litehtml::uint_ptr hdc, const ::litehtml::background_layer &layer, const ::litehtml::uint_ptr image,
                               const ::litehtml::clipping *clip) {
        const auto *found = find(image);
        if (!found || value(layer.clip_box.width) <= 0 || value(layer.clip_box.height) <= 0) return;
        auto &canvas = canvas_of(hdc);
        clip_chain clipped{canvas, clip, outer_clip()};
        const auto placed = tiles(layer);
        clip_scope shape_clip{canvas, background_clip(layer, placed)};
        for (const auto &tile: placed) draw_picture(canvas, *found, tile);
    }

    void container::draw_list_marker(const ::litehtml::uint_ptr hdc, const ::litehtml::list_marker &marker, const ::litehtml::clipping *clip) {
        auto &canvas = canvas_of(hdc);
        clip_chain clipped{canvas, clip, outer_clip()};
        const rect box = rect_of(marker.pos);
        if (marker.image_id) {
            if (const auto *found = find(*marker.image_id)) {
                draw_picture(canvas, *found, {box.left(), box.top(), found->size.width(), found->size.height()});
            }
            return;
        }
        const auto colour = colour_of(marker.color);
        const sc::circle dot{box.center(), std::min(box.width(), box.height()) / 2};
        switch (marker.marker_type) {
            case ::litehtml::list_style_type_disc: canvas.draw(dot, sc::graphics::appearance::filled(colour)); break;
            case ::litehtml::list_style_type_circle: canvas.draw(dot, sc::graphics::stroke{colour, 1}); break;
            case ::litehtml::list_style_type_square: canvas.draw(box, sc::graphics::appearance::filled(colour)); break;
            default: break; // numbers and letters are text litehtml draws itself
        }
    }


    void container::draw_solid_fill(const ::litehtml::uint_ptr hdc, const ::litehtml::background_layer &layer, const ::litehtml::web_color &colour,
                                    const ::litehtml::clipping *clip) {
        if (colour.alpha == 0) return;
        auto &canvas = canvas_of(hdc);
        clip_chain clipped{canvas, clip, outer_clip()};
        const radii corners = radii_of(layer.border_radius);
        const rect visible = visible_of(layer);
        if (!rounded(corners) || inside(rect_of(layer.border_box), visible)) {
            canvas.draw(box_path(rounded(corners) ? rect_of(layer.border_box) : visible, corners), sc::graphics::appearance::filled(colour_of(colour)));
            return;
        }
        clip_scope shape_clip{canvas, rect_path(visible)};
        canvas.draw(box_path(rect_of(layer.border_box), corners), sc::graphics::appearance::filled(colour_of(colour)));
    }

    void container::draw_linear_gradient(const ::litehtml::uint_ptr hdc, const ::litehtml::background_layer &layer,
                                         const ::litehtml::background_layer::linear_gradient &gradient, const ::litehtml::clipping *clip) {
        if (gradient.color_points.empty()) return;
        auto &canvas = canvas_of(hdc);
        clip_chain clipped{canvas, clip, outer_clip()};
        const radii corners = radii_of(layer.border_radius);
        const rect visible = visible_of(layer);
        clip_scope shape_clip{canvas, rounded(corners) ? box_path(rect_of(layer.border_box), corners) : path{}};
        std::vector<sc::graphics::linear_gradient::stop> stops;
        for (const auto &point: gradient.color_points) stops.push_back({point.offset, colour_of(point.color)});
        // The gradient is placed for the origin box's tile; each other tile has it moved along, and
        // is cut to where the background shows.
        for (const auto &tile: tiles(layer)) {
            const double dx = tile.left() - value(layer.origin_box.x), dy = tile.top() - value(layer.origin_box.y);
            const sc::graphics::linear_gradient paint{{gradient.start.x + dx, gradient.start.y + dy}, {gradient.end.x + dx, gradient.end.y + dy}, stops};
            canvas.draw(rect_path(tile.intersect(visible)), sc::graphics::appearance::filled(paint));
        }
    }

    namespace {
        // A gradient sc::graphics::canvas can't draw yet, as the colour halfway through it.
        // TODO: conic gradients.
        ::litehtml::web_color middle_colour(const ::litehtml::background_layer::gradient_base &gradient) {
            if (gradient.color_points.empty()) return {0, 0, 0, 0};
            std::vector<sc::graphics::linear_gradient::stop> stops;
            for (const auto &point: gradient.color_points) stops.push_back({point.offset, colour_of(point.color)});
            const auto middle = sc::graphics::linear_gradient{{0, 0}, {1, 0}, stops}.colour_at(0.5);
            return {static_cast<::litehtml::byte>(middle.red() * 255), static_cast<::litehtml::byte>(middle.green() * 255),
                    static_cast<::litehtml::byte>(middle.blue() * 255), static_cast<::litehtml::byte>(middle.alpha() * 255)};
        }
    }

    void container::draw_radial_gradient(const ::litehtml::uint_ptr hdc, const ::litehtml::background_layer &layer,
                                         const ::litehtml::background_layer::radial_gradient &gradient, const ::litehtml::clipping *clip) {
        if (gradient.color_points.empty()) return;
        auto &canvas = canvas_of(hdc);
        clip_chain clipped{canvas, clip, outer_clip()};
        const radii corners = radii_of(layer.border_radius);
        const rect visible = visible_of(layer);
        clip_scope shape_clip{canvas, rounded(corners) ? box_path(rect_of(layer.border_box), corners) : path{}};
        std::vector<sc::graphics::radial_gradient::stop> stops;
        for (const auto &point: gradient.color_points) stops.push_back({point.offset, colour_of(point.color)});
        // A circle or an ellipse: the unit circle scaled to its radii, placed at its centre for the
        // origin box's tile and moved along for each other, as linear ones are.
        for (const auto &tile: tiles(layer)) {
            const double dx = tile.left() - value(layer.origin_box.x), dy = tile.top() - value(layer.origin_box.y);
            const auto placement = sc::transform::scale(std::max<double>(gradient.radius.x, 0.01), std::max<double>(gradient.radius.y, 0.01))
                                       .then(sc::transform::translate(gradient.position.x + dx, gradient.position.y + dy));
            const sc::graphics::radial_gradient paint{{0, 0}, 1, stops, placement};
            canvas.draw(rect_path(tile.intersect(visible)), sc::graphics::appearance::filled(paint));
        }
    }

    void container::draw_conic_gradient(const ::litehtml::uint_ptr hdc, const ::litehtml::background_layer &layer,
                                        const ::litehtml::background_layer::conic_gradient &gradient, const ::litehtml::clipping *clip) {
        draw_solid_fill(hdc, layer, middle_colour(gradient), clip);
    }


    namespace {
        bool shows(const ::litehtml::border &side) {
            return value(side.width) > 0 && side.color.alpha > 0 && side.style != ::litehtml::border_style_none && side.style != ::litehtml::border_style_hidden;
        }

        // The band between fractions from and to of the border's width, as a ring.
        path ring(const rect &box, const radii &corners, const std::array<double, 4> &widths, const double from, const double to) {
            const auto scaled = [&](const double fraction) {
                return std::array<double, 4>{widths[0] * fraction, widths[1] * fraction, widths[2] * fraction, widths[3] * fraction};
            };
            path out = box_path(inset(box, scaled(from)), inset(corners, scaled(from)));
            out.append(box_path(inset(box, scaled(to)), inset(corners, scaled(to)), false));
            return out;
        }

        // One side's part of the band (a trapezoid, its ends cut on the corners' diagonals).
        polygon side_band(const rect &box, const std::array<double, 4> &widths, const int side, const double from, const double to) {
            const auto at = [&](const double fraction) {
                return inset(box, {widths[0] * fraction, widths[1] * fraction, widths[2] * fraction, widths[3] * fraction});
            };
            const rect outer = at(from), inner = at(to);
            switch (side) {
                case 0: return polygon{{outer.left(), outer.bottom()}, {outer.left(), outer.top()}, {inner.left(), inner.top()}, {inner.left(), inner.bottom()}};
                case 1: return polygon{{outer.left(), outer.top()}, {outer.right(), outer.top()}, {inner.right(), inner.top()}, {inner.left(), inner.top()}};
                case 2: return polygon{{outer.right(), outer.top()}, {outer.right(), outer.bottom()}, {inner.right(), inner.bottom()}, {inner.right(), inner.top()}};
                default: return polygon{{outer.right(), outer.bottom()}, {outer.left(), outer.bottom()}, {inner.left(), inner.bottom()}, {inner.right(), inner.bottom()}};
            }
        }

        // A side's colour for its style: inset darkens the top and left, outset the bottom and right.
        sc::color side_colour(const ::litehtml::border &side, const int which) {
            sc::color colour = colour_of(side.color);
            const bool top_left = which == 0 || which == 1;
            const bool darker = (side.style == ::litehtml::border_style_inset && top_left) || (side.style == ::litehtml::border_style_outset && !top_left);
            if (darker) colour = {colour.red() * 0.6, colour.green() * 0.6, colour.blue() * 0.6, colour.alpha()};
            return colour;
        }

        // Dots or dashes along one side, as squares or bars of its width, clipped to its band.
        void dashes(sc::graphics::canvas &canvas, const rect &box, const std::array<double, 4> &widths, const int side, const ::litehtml::border &border) {
            const double w = border.width;
            const bool dotted = border.style == ::litehtml::border_style_dotted;
            const double on = dotted ? w : 3 * w, period = dotted ? 2 * w : 4 * w;
            const bool across = side == 1 || side == 3;
            const double length = across ? box.width() : box.height();
            const int count = std::max(1, static_cast<int>(std::round((length + period - on) / period)));
            const double step = count > 1 ? (length - on) / (count - 1) : 0; // the ends land on the corners
            sc::group marks;
            for (int i = 0; i < count; ++i) {
                const double along = i * step;
                switch (side) {
                    case 0: marks.push_back(rect{box.left(), box.top() + along, w, on}); break;
                    case 1: marks.push_back(rect{box.left() + along, box.top(), on, w}); break;
                    case 2: marks.push_back(rect{box.right() - w, box.top() + along, w, on}); break;
                    default: marks.push_back(rect{box.left() + along, box.bottom() - w, on, w}); break;
                }
            }
            canvas.draw(marks, sc::graphics::appearance::filled(colour_of(border.color)));
        }
    }

    void container::push_transform(const ::litehtml::uint_ptr, const ::litehtml::transform_matrix &matrix, const ::litehtml::clipping *outer) {
        turned_.push_back({sc::transform{matrix.a, matrix.b, matrix.c, matrix.d, matrix.e, matrix.f}, outer,
                           std::make_shared<sc::graphics::drawing>()});
    }

    void container::pop_transform(const ::litehtml::uint_ptr hdc) {
        if (turned_.empty()) return;
        auto layer = std::move(turned_.back());
        turned_.pop_back();
        auto &picture = *layer.picture;
        const auto &m = layer.placement;
        // Flattened to nothing (scale(0)): it isn't seen.
        if (picture.empty() || std::abs(m.a() * m.d() - m.b() * m.c()) < 1e-12) return;
        // Its items moved to sit inside a page of their own, with room around for what bounds()
        // may not hold (glyphs' overhang): a form is cut to its page.
        const rect area = picture.bounds();
        const double room = 0.25 * std::max(area.width(), area.height()) + 20;
        picture.apply(sc::transform::translate(room - area.left(), room - area.top()));
        picture.page({area.width() + 2 * room, area.height() + 2 * room});
        auto &below = canvas_of(hdc);
        clip_chain clipped{below, layer.outer, outer_clip()};
        // Drawn as an inset: a canvas places a shared drawing through any transform.
        sc::graphics::drawing placed;
        placed.add(std::shared_ptr<const sc::graphics::drawing>{layer.picture},
                   sc::transform::translate(area.left() - room, area.top() - room).then(layer.placement));
        below.draw(placed);
    }

    void container::draw_borders(const ::litehtml::uint_ptr hdc, const ::litehtml::borders &borders, const ::litehtml::position &draw_pos, bool,
                                 const ::litehtml::clipping *clip) {
        const std::array<const ::litehtml::border *, 4> sides{&borders.left, &borders.top, &borders.right, &borders.bottom};
        if (std::ranges::none_of(sides, [](const auto *side) { return shows(*side); })) return;
        auto &canvas = canvas_of(hdc);
        clip_chain clipped{canvas, clip, outer_clip()};
        const rect box = rect_of(draw_pos);
        const radii corners = radii_of(borders.radius);
        std::array<double, 4> widths{};
        for (int i = 0; i < 4; ++i) widths[i] = shows(*sides[i]) ? value(sides[i]->width) : 0;

        // All four sides in one colour and style, solid or double: the ring itself. With a side
        // missing, the ring's inner edge would lie on its outer one there, a band of no width that
        // some viewers (Adobe Reader) still paint as a hairline, so those go side by side instead,
        // and a side without a border draws nothing.
        const auto &first = *std::ranges::find_if(sides, [](const auto *side) { return shows(*side); });
        const bool uniform = std::ranges::all_of(sides, [&](const auto *side) {
            return shows(*side) && side->color == first->color && side->style == first->style;
        });
        const bool solid = first->style == ::litehtml::border_style_solid || first->style == ::litehtml::border_style_groove ||
                           first->style == ::litehtml::border_style_ridge;
        const bool doubled = first->style == ::litehtml::border_style_double;
        if (uniform && (solid || doubled)) {
            const auto fill = sc::graphics::appearance::filled(colour_of(first->color));
            if (doubled) {
                canvas.draw(ring(box, corners, widths, 0, 1.0 / 3), fill);
                canvas.draw(ring(box, corners, widths, 2.0 / 3, 1), fill);
            } else {
                canvas.draw(ring(box, corners, widths, 0, 1), fill);
            }
            return;
        }

        // Otherwise side by side, each a band of its own (a rectangle, or a trapezoid where it
        // meets another side's border), within the ring when the corners are round.
        clip_scope ring_clip{canvas, rounded(corners) ? ring(box, corners, widths, 0, 1) : path{}};
        for (int i = 0; i < 4; ++i) {
            const auto &side = *sides[i];
            if (!shows(side)) continue;
            switch (side.style) {
                case ::litehtml::border_style_dotted:
                case ::litehtml::border_style_dashed: {
                    clip_scope band{canvas, to_path(side_band(box, widths, i, 0, 1))};
                    dashes(canvas, box, widths, i, side);
                    break;
                }
                case ::litehtml::border_style_double:
                    canvas.draw(side_band(box, widths, i, 0, 1.0 / 3), sc::graphics::appearance::filled(colour_of(side.color)));
                    canvas.draw(side_band(box, widths, i, 2.0 / 3, 1), sc::graphics::appearance::filled(colour_of(side.color)));
                    break;
                default: // solid; groove and ridge drawn so too (TODO: their two tones)
                    canvas.draw(side_band(box, widths, i, 0, 1), sc::graphics::appearance::filled(side_colour(side, i)));
                    break;
            }
        }
    }


    void container::draw_combobox_marker(const ::litehtml::uint_ptr hdc, const ::litehtml::position &pos, const ::litehtml::web_color &colour,
                                         const ::litehtml::clipping *clip) {
        auto &canvas = canvas_of(hdc);
        clip_chain clipped{canvas, clip, outer_clip()};
        const rect box = rect_of(pos);
        const double half = std::min(box.width(), box.height()) / 4;
        if (half <= 0) return;
        const point middle = box.center();
        const sc::graphics::stroke pen{colour_of(colour), std::max(1.0, half / 2)};
        canvas.draw(line{{middle.x() - half, middle.y() - half / 2}, {middle.x(), middle.y() + half / 2}}, pen);
        canvas.draw(line{{middle.x(), middle.y() + half / 2}, {middle.x() + half, middle.y() - half / 2}}, pen);
    }

    void container::draw_checkbox_marker(const ::litehtml::uint_ptr hdc, const ::litehtml::position &pos, const ::litehtml::web_color &colour,
                                         const ::litehtml::clipping *clip) {
        auto &canvas = canvas_of(hdc);
        clip_chain clipped{canvas, clip, outer_clip()};
        const rect box = rect_of(pos);
        const double side = std::min(box.width(), box.height());
        if (side <= 0) return;
        const double x = box.center().x() - side / 2, y = box.center().y() - side / 2;
        const sc::graphics::stroke pen{colour_of(colour), std::max(1.0, side / 8)};
        canvas.draw(line{{x + side * 0.2, y + side * 0.5}, {x + side * 0.42, y + side * 0.72}}, pen);
        canvas.draw(line{{x + side * 0.42, y + side * 0.72}, {x + side * 0.8, y + side * 0.28}}, pen);
    }


    void container::set_caption(const char *text) { caption = text ? text : ""; }

    void container::set_base_url(const char *base_url) {
        if (base_url && *base_url) base_url_ = html::resolve(base_url, settings_.base_url);
    }

    void container::link(const std::shared_ptr<::litehtml::document> &, const ::litehtml::element::ptr &) {
    }

    void container::on_anchor_click(const char *, const ::litehtml::element::ptr &) {
    }

    void container::on_mouse_event(const ::litehtml::element::ptr &, ::litehtml::mouse_event) {
    }

    void container::set_cursor(const char *) {
    }

    void container::import_css(std::string &text, const std::string &url, std::string &baseurl) {
        const auto where = resolved(url.c_str(), baseurl.c_str());
        text = shortened(settings_.fetch(where).value_or(""));
        baseurl = where; // what the stylesheet's own URLs are relative to
    }

    void container::get_viewport(::litehtml::position &viewport) const {
        viewport = {0, 0, px(layout_width), px(viewport_height())};
    }

    namespace {
        // An inline <svg>, emptied by take_svg(): a replaced element, as an <img> is, drawn from the
        // SVG taken out of the HTML. It inherits the page's font where the SVG doesn't set one.
        class inline_svg final : public ::litehtml::el_image {
        public:
            inline_svg(const std::shared_ptr<::litehtml::document> &doc, container &host, const svg_source &source)
                : el_image(doc), host_(host), source_(source) {}

            // width and height as SVG reads them: CSS lengths (50mm, 2in, 3em), where <img> takes
            // pixels and percentages only (those stay as el_image maps them).
            void parse_attributes() override {
                el_image::parse_attributes();
                for (const auto &[name, property]: {std::pair{"width", ::litehtml::_width_}, std::pair{"height", ::litehtml::_height_}}) {
                    const char *given = get_attr(name);
                    if (!given) continue;
                    std::string_view text{given};
                    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
                    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
                    const bool unit = !text.empty() && std::isalpha(static_cast<unsigned char>(text.back())) && text != "auto" &&
                                      (std::isdigit(static_cast<unsigned char>(text.front())) || text.front() == '.');
                    if (unit) add_attr_property(property, ::litehtml::tokenize(std::string{text}));
                }
            }

            void compute_styles(const bool recursive) override {
                el_image::compute_styles(recursive);
                std::vector<std::pair<std::string, std::string> > inherited;
                const auto [family, size] = host_.font_of(css().get_font());
                if (!source_.sets("font-family") && !family.empty()) inherited.emplace_back("font-family", family);
                if (!source_.sets("font-size") && size > 0) {
                    char text[32];
                    std::snprintf(text, sizeof text, "%g", size);
                    inherited.emplace_back("font-size", text);
                }
                image_ = host_.inline_picture(source_.xml(inherited));
            }

            void get_content_size(::litehtml::size &size, ::litehtml::pixel_t) override {
                host_.get_image_size(image_, size);
            }

            // As el_image draws: the picture as its content box's background.
            void draw(const ::litehtml::uint_ptr hdc, const ::litehtml::pixel_t x, const ::litehtml::pixel_t y, const ::litehtml::position *clip,
                      const ::litehtml::clipping *clip_chain, const std::shared_ptr<::litehtml::render_item> &ri) override {
                html_tag::draw(hdc, x, y, clip, clip_chain, ri);
                ::litehtml::position pos = ri->pos();
                pos.x += x;
                pos.y += y;
                pos.round();
                if (!pos.does_intersect(clip) || pos.width <= px(0) || pos.height <= px(0)) return;
                ::litehtml::background_layer layer;
                layer.clip_box = pos;
                layer.origin_box = pos;
                layer.border_box = pos;
                layer.border_box += ri->get_paddings();
                layer.border_box += ri->get_borders();
                layer.repeat = ::litehtml::background_repeat_no_repeat;
                layer.border_radius = css().get_borders().radius.calc_percents(layer.border_box.width, layer.border_box.height);
                host_.draw_image(hdc, layer, image_, clip_chain);
            }

            std::string dump_get_name() override { return "svg"; }

        private:
            container &host_;
            const svg_source &source_; // in host_.inline_svgs, which outlives the document's elements
            ::litehtml::uint_ptr image_ = 0;
        };
    }

    ::litehtml::uint_ptr container::inline_picture(const std::string &xml) {
        auto &url = pictures_->inline_svgs[xml];
        if (!url.empty()) return image_id(url);
        url = "sc-inline-svg:" + std::to_string(pictures_->inline_svgs.size());
        auto &slot = pictures_->pictures[url];
        try {
            auto vector = sc::graphics::drawing::from_svg(xml);
            const auto page = vector.page().area() > 0 ? vector.page() : sc::size{vector.bounds().right(), vector.bounds().bottom()};
            slot = picture{std::nullopt, std::make_shared<const sc::graphics::drawing>(std::move(vector)), page};
        } catch (const std::runtime_error &) {
            // Not SVG it can read: nothing drawn, as for an <img> of it.
        }
        return image_id(url);
    }

    std::pair<std::string, double> container::font_of(const ::litehtml::uint_ptr font) const {
        if (font == 0 || font > fonts_.size() || !fonts_[font - 1]) return {};
        return {fonts_[font - 1]->font.family, fonts_[font - 1]->font.size};
    }

    ::litehtml::element::ptr container::create_element(const char *tag_name, const ::litehtml::string_map &attributes,
                                                       const std::shared_ptr<::litehtml::document> &doc) {
        if (std::strcmp(tag_name, "svg") != 0) return nullptr; // litehtml's own elements
        const auto marked = attributes.find(inline_svg_attribute);
        if (marked == attributes.end()) return nullptr;
        std::size_t index = 0;
        const auto &text = marked->second;
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), index);
        if (error != std::errc{} || end != text.data() + text.size() || index >= inline_svgs.size()) return nullptr;
        return std::make_shared<inline_svg>(doc, *this, inline_svgs[index]);
    }

    void container::get_media_features(::litehtml::media_features &media) const {
        media.type = settings_.media == "screen" ? ::litehtml::media_type_screen : ::litehtml::media_type_print;
        media.width = px(layout_width);
        media.height = px(viewport_height());
        media.device_width = media.width;
        media.device_height = media.height;
        media.color = 8;
        media.monochrome = 0;
        media.color_index = 256;
        media.resolution = 96;
    }

    void container::get_language(std::string &language, std::string &culture) const {
        language = "en";
        culture.clear();
    }
}
