// Optic Bench in the Optic look: black, white pills, one bitmap font, hard pixel edges.
#include "bench_ui.h"

#include "../../bench/bench_reference.h"
#include "../velvet/json_lite.h"
#include "gfx2d.h"

#include <png.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>

extern "C" {
extern const lv_font_t velvet_ter_b14;
extern const lv_font_t velvet_ter_b16;
extern const lv_font_t velvet_ter_b18;
}

namespace bench {

namespace {

constexpr uint32_t kBg = 0x000000, kDark = 0x262626, kWhite = 0xffffff, kGrey = 0x999999, kFaint = 0x7c7c7c, kInk = 0x000000;
constexpr uint32_t kUp = 0x05CE78, kDown = 0xff5a4f;      // a gain, a loss
constexpr int kCols = 38;                                  // characters of the small font across the screen
constexpr int kDetailPages = GrpCount + 2;                 // the seven groups, then System and Run
constexpr const char* kBoardBy[] = {"overall", "cpu", "ram", "storage", "graphics"};
constexpr const char* kBoardTitle[] = {"Top: Overall", "Top: CPU", "Top: RAM", "Top: Storage", "Top: Graphics"};
constexpr int kBoardRows = 8, kHistRows = 7;
constexpr double kOverhead = 1.15;                         // whole run / the tests' planned time, as measured on the device

lv_color_t C(uint32_t hex) { return lv_color_hex(hex); }
lv_font_t* fnt(const lv_font_t& f) { return const_cast<lv_font_t*>(&f); }

lv_obj_t* plain(lv_obj_t* parent) {
    lv_obj_t* o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}
lv_obj_t* pill(lv_obj_t* parent, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color, int32_t radius = -1) {
    lv_obj_t* o = plain(parent);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, C(color), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, radius < 0 ? h / 2 : radius, 0);
    return o;
}
lv_obj_t* label(lv_obj_t* parent, const char* text, lv_font_t* font, uint32_t color, int32_t x, int32_t y) {
    lv_obj_t* l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, C(color), 0);
    lv_obj_set_pos(l, x, y);
    return l;
}
int32_t text_width(lv_obj_t* l) {
    lv_obj_update_layout(l);
    return lv_obj_get_width(l);
}
// text whose right edge sits at `right`
lv_obj_t* label_right(lv_obj_t* parent, const char* text, lv_font_t* font, uint32_t color, int32_t right, int32_t y) {
    lv_obj_t* l = label(parent, text, font, color, 0, y);
    lv_obj_set_x(l, right - text_width(l));
    return l;
}
lv_obj_t* text_pill(lv_obj_t* parent, const char* text, lv_font_t* font, uint32_t bg, uint32_t fg, int32_t x, int32_t y, int32_t h, int32_t pad) {
    lv_obj_t* p = pill(parent, x, y, 10, h, bg);
    lv_obj_t* l = label(p, text, font, fg, pad, (h - lv_font_get_line_height(font)) / 2);
    lv_obj_set_width(p, text_width(l) + pad * 2);
    return p;
}

// Only what the bitmap font can draw: printable ASCII. Anything else becomes '?'.
std::string ascii(const std::string& s) {
    std::string o;
    for (const char ch : s) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (c >= 32 && c < 127) o += ch;
        else if (c == '\n') o += ' ';
        else if ((c & 0xC0) != 0x80) o += '?';
    }
    return o;
}
std::vector<std::string> wrap(const std::string& text, int cols) {
    std::vector<std::string> out;
    std::string line;
    size_t i = 0;
    while (i < text.size()) {
        if (text[i] == '\n') { out.push_back(line); line.clear(); ++i; continue; }
        size_t j = text.find_first_of(" \n", i);
        if (j == std::string::npos) j = text.size();
        std::string word = text.substr(i, j - i);
        while (static_cast<int>(word.size()) > cols) {
            if (!line.empty()) { out.push_back(line); line.clear(); }
            out.push_back(word.substr(0, static_cast<size_t>(cols)));
            word = word.substr(static_cast<size_t>(cols));
        }
        if (!line.empty() && static_cast<int>(line.size() + 1 + word.size()) > cols) { out.push_back(line); line.clear(); }
        if (!line.empty() && !word.empty()) line += ' ';
        line += word;
        i = j;
        if (i < text.size() && text[i] == ' ') ++i;
    }
    if (!line.empty()) out.push_back(line);
    return out;
}
std::string fit(const std::string& s, size_t cols) { return s.size() <= cols ? s : s.substr(0, cols - 1) + "~"; }

bool is_enter(uint32_t k) { return k == LV_KEY_ENTER; }
bool is_up(uint32_t k) { return k == LV_KEY_UP || k == ';'; }
bool is_down(uint32_t k) { return k == LV_KEY_DOWN || k == '.'; }
bool is_left(uint32_t k) { return k == LV_KEY_LEFT || k == ','; }
bool is_right(uint32_t k) { return k == LV_KEY_RIGHT || k == '/'; }

std::string score_text(double s) {
    if (!(s > 0)) return "--";
    char b[24];
    if (s >= 99999.5) std::snprintf(b, sizeof b, "%.0fk", std::min(s / 1000.0, 99999.0));   // only with placeholder references
    else std::snprintf(b, sizeof b, "%.0f", s);
    return b;
}
std::string percent_text(double now, double then) {
    if (!(now > 0) || !(then > 0)) return "";
    char b[24];
    std::snprintf(b, sizeof b, "%+.1f%%", (now / then - 1.0) * 100.0);
    return b;
}
std::string stamp(long t, const char* fmt = "%Y-%m-%d %H:%M") {
    if (t <= 0) return "";
    const std::time_t tt = t;
    char b[24];
    std::strftime(b, sizeof b, fmt, std::localtime(&tt));
    return b;
}

void nt_box(lv_layer_t* l, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t col, int32_t radius = 0) {
    lv_draw_rect_dsc_t r;
    lv_draw_rect_dsc_init(&r);
    r.bg_color = C(col);
    r.radius = radius;
    const lv_area_t a{x, y, x + w - 1, y + h - 1};
    lv_draw_rect(l, &r, &a);
}

// ---- pixel letters, 5x7 dots: the mark and the big score
const char* const kGlyph[][7] = {
    {"01110", "10001", "10011", "10101", "11001", "10001", "01110"},   // 0
    {"00100", "01100", "00100", "00100", "00100", "00100", "01110"},   // 1
    {"01110", "10001", "00001", "00010", "00100", "01000", "11111"},   // 2
    {"11110", "00001", "00001", "01110", "00001", "00001", "11110"},   // 3
    {"00010", "00110", "01010", "10010", "11111", "00010", "00010"},   // 4
    {"11111", "10000", "11110", "00001", "00001", "10001", "01110"},   // 5
    {"00110", "01000", "10000", "11110", "10001", "10001", "01110"},   // 6
    {"11111", "00001", "00010", "00100", "01000", "01000", "01000"},   // 7
    {"01110", "10001", "10001", "01110", "10001", "10001", "01110"},   // 8
    {"01110", "10001", "10001", "01111", "00001", "00010", "01100"},   // 9
    {"00000", "00000", "00000", "11111", "00000", "00000", "00000"},   // -
    {"01110", "10001", "10001", "10001", "10001", "10001", "01110"},   // O
    {"11110", "10001", "10001", "11110", "10000", "10000", "10000"},   // P
    {"11111", "00100", "00100", "00100", "00100", "00100", "00100"},   // T
    {"01110", "00100", "00100", "00100", "00100", "00100", "01110"},   // I
    {"01110", "10001", "10000", "10000", "10000", "10001", "01110"},   // C
    {"11110", "10001", "10001", "11110", "10001", "10001", "11110"},   // B
    {"11111", "10000", "10000", "11110", "10000", "10000", "11111"},   // E
    {"10001", "11001", "10101", "10011", "10001", "10001", "10001"},   // N
    {"10001", "10001", "10001", "11111", "10001", "10001", "10001"},   // H
};
int glyph_of(char c) {
    static const char* order = "0123456789-OPTICBENH";
    const char* at = std::strchr(order, c);
    return at && c ? static_cast<int>(at - order) : -1;
}
// dots of pw x ph screen pixels, `gap` dots between letters
void pixel_text(lv_layer_t* l, const char* text, int32_t x, int32_t y, int32_t pw, int32_t ph, uint32_t col, int32_t gap = 1) {
    for (const char* c = text; *c; ++c) {
        const int g = glyph_of(*c);
        if (g >= 0)
            for (int r = 0; r < 7; ++r)
                for (int k = 0; k < 5; ++k) {          // one box per run of dots, not per dot
                    if (kGlyph[g][r][k] != '1') continue;
                    int e = k;
                    while (e + 1 < 5 && kGlyph[g][r][e + 1] == '1') ++e;
                    nt_box(l, x + k * pw, y + r * ph, (e - k + 1) * pw, ph, col);
                    k = e;
                }
        x += (5 + gap) * pw;
    }
}
// BENCH is five letters in a block made for three: its letters are four dots wide (as on the icon)
const char* const kBench[5][7] = {
    {"1110", "1001", "1001", "1110", "1001", "1001", "1110"},   // B
    {"1111", "1000", "1000", "1110", "1000", "1000", "1111"},   // E
    {"1001", "1101", "1101", "1011", "1011", "1001", "1001"},   // N
    {"0111", "1000", "1000", "1000", "1000", "1000", "0111"},   // C
    {"1001", "1001", "1001", "1111", "1001", "1001", "1001"},   // H
};
// The mark, as on the launcher's icon: OPTIC spread over a white block with BENCH cut out of it.
void draw_mark(lv_layer_t* l, int32_t x, int32_t y, int32_t w, int32_t h) {
    const int32_t py = std::max<int32_t>(1, (h * 30 / 100 + 3) / 7), ow = std::max<int32_t>(1, (w - 16) / 29);
    const int32_t gap = (w - 5 * 5 * ow) / 4, top = y - h * 22 / 100 - 7 * py;
    const char* o = "OPTIC";
    for (int i = 0; i < 5; ++i) {
        const char one[2] = {o[i], 0};
        pixel_text(l, one, x + i * (5 * ow + gap), top, ow, py, kWhite, 0);
    }
    nt_box(l, x, y, w, h, kWhite, h * 22 / 100);
    const int32_t pw = std::max<int32_t>(1, (w - 12) / 24), ph = std::max<int32_t>(1, h * 78 / 100 / 7);
    int32_t lx = x + (w - 24 * pw) / 2;
    const int32_t ly = y + (h - 7 * ph) / 2;
    for (const auto& g : kBench) {
        for (int r = 0; r < 7; ++r)
            for (int k = 0; k < 4; ++k)
                if (g[r][k] == '1') nt_box(l, lx + k * pw, ly + r * ph, pw, ph, kBg);
        lx += 5 * pw;
    }
}

bool write_png(const std::string& path, lv_draw_buf_t* snap) {
    FILE* fp = std::fopen(path.c_str(), "wb");
    if (!fp) return false;
    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    png_infop info = png ? png_create_info_struct(png) : nullptr;
    if (!png || !info || setjmp(png_jmpbuf(png))) {
        if (png) png_destroy_write_struct(&png, info ? &info : nullptr);
        std::fclose(fp);
        return false;
    }
    const auto w = snap->header.w, h = snap->header.h;
    png_init_io(png, fp);
    png_set_IHDR(png, info, w, h, 8, PNG_COLOR_TYPE_RGBA, PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    png_write_info(png, info);
    std::vector<uint8_t> row(w * 4);
    const auto* src = static_cast<const uint8_t*>(snap->data);
    for (uint32_t y = 0; y < h; ++y) {
        const uint8_t* s = src + y * snap->header.stride;
        for (uint32_t x = 0; x < w; ++x) {
            row[x * 4 + 0] = s[x * 4 + 2];
            row[x * 4 + 1] = s[x * 4 + 1];
            row[x * 4 + 2] = s[x * 4 + 0];
            row[x * 4 + 3] = 255;
        }
        png_write_row(png, row.data());
    }
    png_write_end(png, nullptr);
    png_destroy_write_struct(&png, &info);
    std::fclose(fp);
    return true;
}

const char* group_long_name(int g, const Result& r) {
    static const char* const names[GrpCount] = {"CPU: one core", "CPU: four threads", "RAM", "Storage: the card", "2D: off-screen",
                                                "2D: on the panel", "GPU"};
    (void)r;
    return names[g];
}
// "Graphics" only when a GPU test is part of it; otherwise the section is honestly "2D drawing"
const char* section_title(int s, const Result& r) {
    if (s == SecGraphics && !r.has_gpu()) return "2D drawing";
    return kSectionName[s];
}

const char* const kAbout[3][7] = {
    {"", "", "", "", "", "", ""},
    {"The board knows this device only", "as a hash of its CPU serial and an", "app salt, sent only when you share", "a result: never the serial itself,",
     "MAC addresses or the hostname.", "", "The server keeps a hash of that hash."},
    {"2D: LVGL scenes drawn the way apps", "draw, off-screen and on the panel.", "GPU: a GLES 2 scene through EGL and", "GBM, if the device has that stack.",
     "If not, there is no GPU test and the", "section is named 2D drawing.", ""},
};

}  // namespace

BenchUI::BenchUI(QuitFn quit, void* quit_user, lv_display_t* display) : quit_(quit), quit_user_(quit_user), display_(display) {}

BenchUI::~BenchUI() {
    ctl_.cancel = true;
    if (worker_.joinable()) worker_.join();
    scene_.reset();
    if (shot_timer_) lv_timer_delete(shot_timer_);
    if (timer_) lv_timer_delete(timer_);
}

void BenchUI::build() {
    f_.big = fnt(velvet_ter_b18);
    f_.mid = fnt(velvet_ter_b16);
    f_.small = fnt(velvet_ter_b14);
    root_ = lv_obj_create(nullptr);
    lv_obj_remove_style_all(root_);
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(root_, C(kBg), 0);
    lv_obj_set_style_bg_opa(root_, LV_OPA_COVER, 0);
    lv_screen_load(root_);
    if (const char* q = std::getenv("OPTIC_BENCH_QUICK"); q && *q) {       // testing: shorter tests
        const double v = std::atof(q);
        if (v >= 0.02 && v <= 1.0) scale_ = v;
    }
    storage_dir_ = default_storage_dir();
    history_ = load_history();
    board_ = make_board();
    device_id_ = device_id();
    code_ = short_code(device_id_);
    nick_ = load_nick();
    timer_ = lv_timer_create(tick_cb, 60, this);
    show(Scr::Splash);
    splash_until_ = lv_tick_get() + 1100;
}

// ---------------------------------------------------------------- shared pieces

void BenchUI::chrome(const char* title) { text_pill(page_, title, f_.small, kWhite, kInk, 4, 4, 20, 10); }

void BenchUI::hint_line(const std::vector<std::pair<const char*, const char*>>& items) {
    int32_t x = 316;
    for (auto it = items.rbegin(); it != items.rend(); ++it) {
        lv_obj_t* t = label(page_, it->second, f_.small, kGrey, 0, 152);
        x -= text_width(t);
        lv_obj_set_x(t, x);
        x -= 4;
        lv_obj_t* cap = text_pill(page_, it->first, f_.small, kWhite, kInk, 0, 151, 16, 5);
        lv_obj_update_layout(cap);
        x -= lv_obj_get_width(cap);
        lv_obj_set_x(cap, x);
        x -= 10;
    }
}

void BenchUI::toast(const std::string& text, uint32_t ms) {
    if (!toast_) {
        toast_ = pill(lv_layer_top(), 60, 4, 200, 20, kWhite, 10);
        toast_lbl_ = label(toast_, "", f_.small, kInk, 10, 3);
        lv_obj_set_style_text_align(toast_lbl_, LV_TEXT_ALIGN_CENTER, 0);
    }
    std::vector<std::string> lines = wrap(ascii(text), 36);
    std::string shown = lines.empty() ? std::string() : lines[0];
    if (lines.size() > 1) shown += "\n" + fit(lines[1], 36);
    lv_label_set_text(toast_lbl_, shown.c_str());
    const int32_t w = text_width(toast_lbl_) + 20;
    lv_obj_set_size(toast_, w, lines.size() > 1 ? 36 : 20);
    lv_obj_set_x(toast_, (320 - w) / 2);
    lv_obj_remove_flag(toast_, LV_OBJ_FLAG_HIDDEN);
    toast_until_ = lv_tick_get() + ms;
}

void BenchUI::quit_hint(bool on) {
    if (quit_bar_) { lv_obj_delete(quit_bar_); quit_bar_ = nullptr; }
    if (!on || !page_) return;
    quit_bar_ = pill(page_, 90, 76, 140, 20, kWhite);
    lv_obj_t* fill = pill(quit_bar_, 2, 2, 4, 16, kDark);
    label(quit_bar_, "Hold to quit", f_.small, kGrey, 22, 3);
    lv_obj_move_foreground(quit_bar_);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, fill);
    lv_anim_set_exec_cb(&a, [](void* o, int32_t v) { lv_obj_set_width(static_cast<lv_obj_t*>(o), v); });
    lv_anim_set_values(&a, 4, 136);
    lv_anim_set_duration(&a, 650);
    lv_anim_start(&a);
}

const Result* BenchUI::last_other(const Result& r) const {
    for (auto it = history_.rbegin(); it != history_.rend(); ++it)
        if (it->when != r.when && it->when < r.when && it->complete()) return &*it;
    return nullptr;
}
const Result* BenchUI::best_other(const Result& r) const {
    const Result* best = nullptr;
    for (const Result& h : history_)
        if (h.when != r.when && h.complete() && (!best || h.scores.overall > best->scores.overall)) best = &h;
    return best;
}

// ---------------------------------------------------------------- screens

void BenchUI::show(Scr s) {
    if (page_) lv_obj_delete(page_);
    box_ = art_ = quit_bar_ = entry_lbl_ = entry_note_ = nullptr;
    run_title_ = run_test_ = run_bar_ = run_all_ = run_left_ = run_count_ = nullptr;
    scr_ = s;
    page_ = plain(root_);
    lv_obj_set_size(page_, 320, 170);
    switch (s) {
        case Scr::Splash:
            art_ = plain(page_);
            lv_obj_set_size(art_, 320, 170);
            lv_obj_add_event_cb(art_, [](lv_event_t* e) { draw_mark(lv_event_get_layer(e), 76, 68, 168, 58); }, LV_EVENT_DRAW_MAIN, nullptr);
            break;
        case Scr::Home:
            chrome("Optic Bench");
            label_right(page_, ("Device " + code_).c_str(), f_.small, kGrey, 312, 7);
            box_ = plain(page_);
            lv_obj_set_pos(box_, 0, 32);
            lv_obj_set_size(box_, 320, 116);
            hint_line({{"OK", "Choose"}, {"ESC", "Quit"}});
            render_home();
            break;
        case Scr::Running: {
            chrome("Running");
            run_count_ = label(page_, "", f_.small, kGrey, 0, 7);
            run_title_ = label(page_, "", f_.big, kWhite, 8, 38);
            run_test_ = label(page_, "", f_.small, kGrey, 8, 62);
            pill(page_, 8, 84, 304, 12, kDark);
            run_bar_ = pill(page_, 8, 84, 12, 12, kWhite);
            label(page_, "Whole run", f_.small, kGrey, 8, 106);
            run_left_ = label(page_, "", f_.small, kWhite, 0, 106);
            pill(page_, 8, 126, 304, 6, kDark);
            run_all_ = pill(page_, 8, 126, 6, 6, kGrey);
            hint_line({{"ESC", "Cancel"}});
            render_running(true);
            break;
        }
        case Scr::Summary: {
            chrome(shown_new_ ? "Result" : "Past result");
            label_right(page_, stamp(shown_.when).c_str(), f_.small, kGrey, 312, 7);
            // left: the overall score in big pixel digits
            label(page_, "Overall", f_.small, kGrey, 10, 30);
            art_ = plain(page_);
            lv_obj_set_pos(art_, 10, 48);
            lv_obj_set_size(art_, 116, 28);
            lv_obj_add_event_cb(art_, [](lv_event_t* e) {
                auto* self = static_cast<BenchUI*>(lv_event_get_user_data(e));
                lv_area_t a;
                lv_obj_get_coords(self->art_, &a);
                char digits[24] = "----";
                if (self->shown_.complete()) std::snprintf(digits, sizeof digits, "%.0f", std::min(self->shown_.scores.overall, 99999999.0));
                const size_t n = std::strlen(digits);
                pixel_text(lv_event_get_layer(e), digits, a.x1, a.y1, n > 6 ? 2 : n > 4 ? 3 : 4, 4, kWhite, 1);
            }, LV_EVENT_DRAW_MAIN, this);
            if (shown_.complete()) {
                const Result* last = last_other(shown_);
                const Result* best = best_other(shown_);
                int32_t y = 84;
                for (const auto& row : {std::make_pair("Last", last), std::make_pair("Best", best)}) {
                    if (!row.second) continue;
                    label(page_, row.first, f_.small, kGrey, 10, y);
                    label(page_, score_text(row.second->scores.overall).c_str(), f_.small, kWhite, 46, y);
                    const double d = shown_.scores.overall / row.second->scores.overall - 1.0;
                    label(page_, percent_text(shown_.scores.overall, row.second->scores.overall).c_str(), f_.small,
                          std::fabs(d) < 0.0005 ? kGrey : d > 0 ? kUp : kDown, 82, y);
                    y += 16;
                }
                if (!last && !best) label(page_, "First run here", f_.small, kGrey, 10, 84);
                label(page_, ref::kReferenceMeasured ? "1000 = reference" : "no reference yet", f_.small, kFaint, 10, 120);
            } else {
                label(page_, "Not complete:", f_.small, kDown, 10, 84);
                label(page_, "see the details", f_.small, kGrey, 10, 100);
            }
            // right: the four sections
            for (int k = 0; k < SecCount; ++k) {
                const int32_t y = 30 + k * 29;
                pill(page_, 148, y, 164, 24, kDark, 8);
                label(page_, section_title(k, shown_), f_.small, kWhite, 158, y + 5);
                label_right(page_, score_text(shown_.scores.section[k]).c_str(), f_.mid, kWhite, 302, y + 4);
            }
            if (shown_.complete()) hint_line({{"OK", "Share"}, {">", "Details"}, {"ESC", "Back"}});
            else hint_line({{">", "Details"}, {"ESC", "Back"}});
            break;
        }
        case Scr::Details:
            box_ = plain(page_);
            lv_obj_set_size(box_, 320, 170);
            hint_line({{"< >", "Page"}, {"ESC", "Back"}});
            render_details();
            break;
        case Scr::History:
            chrome("History");
            box_ = plain(page_);
            lv_obj_set_pos(box_, 0, 0);
            lv_obj_set_size(box_, 320, 150);
            hint_line({{"OK", "Open"}, {"ESC", "Back"}});
            render_history();
            break;
        case Scr::Share:
            chrome("Share to the board");
            box_ = plain(page_);
            lv_obj_set_pos(box_, 0, 28);
            lv_obj_set_size(box_, 320, 122);
            render_share();
            break;
        case Scr::Nick:
            chrome("Name on the board");
            label(page_, "Optional. 3 to 20 of a-z, 0-9 and _", f_.small, kGrey, 8, 34);
            pill(page_, 4, 56, 312, 24, kDark, 8);
            entry_lbl_ = label(page_, "", f_.small, kWhite, 12, 61);
            entry_note_ = label(page_, "", f_.small, kWhite, 8, 92);
            label(page_, "Leave it empty to show only the", f_.small, kGrey, 8, 112);
            label(page_, ("device code " + code_ + ".").c_str(), f_.small, kGrey, 8, 128);
            hint_line({{"OK", "Save"}, {"ESC", "Back"}});
            render_entry();
            break;
        case Scr::Board:
            box_ = plain(page_);
            lv_obj_set_size(box_, 320, 170);
            hint_line({{"< >", "Section"}, {"ESC", "Back"}});
            render_board();
            break;
        case Scr::About:
            art_ = plain(page_);
            lv_obj_set_size(art_, 320, 170);
            lv_obj_add_event_cb(art_, [](lv_event_t* e) {
                auto* self = static_cast<BenchUI*>(lv_event_get_user_data(e));
                if (self->about_page_ == 0) draw_mark(lv_event_get_layer(e), 14, 50, 124, 44);
            }, LV_EVENT_DRAW_MAIN, this);
            if (about_page_ == 0) {
                label(page_, "Optic Bench", f_.big, kWhite, 156, 28);
                label(page_, "version " OPTIC_BENCH_VERSION, f_.small, kGrey, 156, 52);
                label(page_, "by sl01220", f_.small, kWhite, 156, 72);
                label(page_, "A benchmark for the", f_.small, kGrey, 156, 96);
                label(page_, "CardputerZero.", f_.small, kGrey, 156, 112);
                label(page_, ref::kReferenceMeasured ? "1000 = the developer's unit, one run" : "The reference numbers are placeholders", f_.small, kFaint, 8, 132);
            } else {
                chrome(about_page_ == 1 ? "Your device's id" : "The graphics test");
                for (int i = 0; i < 7; ++i) label(page_, kAbout[about_page_][i], f_.small, i < 5 || about_page_ == 2 ? kWhite : kGrey, 8, 32 + i * 16);
            }
            {
                char b[24];
                std::snprintf(b, sizeof b, "%d/3", about_page_ + 1);
                label(page_, b, f_.small, kFaint, 8, 152);
            }
            hint_line({{">", "More"}, {"ESC", "Back"}});
            break;
    }
}

void BenchUI::render_home() {
    if (!box_) return;
    lv_obj_clean(box_);
    const Result* last = history_.empty() ? nullptr : &history_.back();
    char runs[24];
    std::snprintf(runs, sizeof runs, "%d %s", static_cast<int>(history_.size()), history_.size() == 1 ? "run" : "runs");
    char took[32];
    std::snprintf(took, sizeof took, "about %d min", std::max(1, static_cast<int>(std::lround(planned_seconds() * scale_ * kOverhead / 60.0))));
    const std::string srv = board_->server();
    const std::pair<const char*, std::string> items[] = {
        {"Run the benchmark", took},
        {"Last result", last ? score_text(last->scores.overall) : "none yet"},
        {"History", runs},
        {"Board", srv.empty() ? "no server set" : "top 10"},
        {"About", "v" OPTIC_BENCH_VERSION},
    };
    menu_sel_ = std::max(0, std::min(4, menu_sel_));
    for (int i = 0; i < 5; ++i) {
        const bool sel = i == menu_sel_;
        const int32_t y = i * 23;
        pill(box_, 4, y, 312, 20, sel ? kWhite : kDark);
        label(box_, items[i].first, f_.small, sel ? kInk : kWhite, 14, y + 3);
        label_right(box_, items[i].second.c_str(), f_.small, sel ? kInk : kGrey, 306, y + 3);
    }
}

void BenchUI::render_running(bool force) {
    if (scr_ != Scr::Running || !run_title_) return;
    if (!force && lv_tick_elaps(progress_drawn_) < 500) return;       // twice a second: the tests need the CPU
    progress_drawn_ = lv_tick_get();
    const int spec = std::max(0, std::min(kSpecCount - 1, ctl_.spec.load()));
    const double frac = ctl_.permille.load() / 1000.0;
    const Spec& s = kSpecs[spec];
    lv_label_set_text(run_title_, group_long_name(s.group, run_));
    lv_label_set_text(run_test_, s.name);
    char b[40];
    std::snprintf(b, sizeof b, "%d/%d", spec + 1, kSpecCount);
    lv_label_set_text(run_count_, b);
    lv_obj_set_x(run_count_, 312 - text_width(run_count_));
    lv_obj_set_width(run_bar_, 12 + static_cast<int32_t>(292 * frac));
    const double total = planned_seconds(), left = std::max(0.0, planned_seconds(spec) - s.seconds * frac) * scale_;
    lv_obj_set_width(run_all_, 6 + static_cast<int32_t>(298 * (1.0 - left / (total * scale_))));
    // the tests' own time plus what goes on between them (making the data, starting the GPU
    // driver): about 15% on the device; shown in steps of 5 s so the number does not jitter
    const int secs = static_cast<int>(std::ceil(left * kOverhead / 5.0)) * 5;
    std::snprintf(b, sizeof b, "about %d:%02d left", secs / 60, secs % 60);
    lv_label_set_text(run_left_, b);
    lv_obj_set_x(run_left_, 312 - text_width(run_left_));
}

void BenchUI::render_details() {
    if (!box_) return;
    lv_obj_clean(box_);
    const Result& r = shown_;
    char pg[24];
    std::snprintf(pg, sizeof pg, "%d/%d", detail_page_ + 1, kDetailPages);
    label(box_, pg, f_.small, kFaint, 8, 152);
    auto line = [&](int row, const std::string& left, const std::string& right, uint32_t rc = kWhite) {
        label(box_, fit(left, 14).c_str(), f_.small, kGrey, 8, 30 + row * 15);
        label(box_, fit(ascii(right), 23).c_str(), f_.small, rc, 124, 30 + row * 15);
    };
    char b[96];
    if (detail_page_ < GrpCount) {
        const int g = detail_page_;
        text_pill(box_, group_long_name(g, r), f_.small, kWhite, kInk, 4, 4, 20, 10);
        if (g == GrpGpu && !r.has_gpu() && r.find("gpu_fps")->status != Status::Failed) {
            label(box_, "No GPU test in this result.", f_.small, kWhite, 8, 32);
            const std::string why = r.ctx.gpu_why.empty() ? "It was not run." : r.ctx.gpu_why;
            int row = 0;
            for (const std::string& ln : wrap(ascii("Why: " + why), kCols)) {
                if (row >= 4) break;
                label(box_, ln.c_str(), f_.small, kGrey, 8, 50 + row * 15);
                ++row;
            }
            label(box_, "The section counts 2D drawing only.", f_.small, kGrey, 8, 116);
            return;
        }
        label_right(box_, score_text(r.scores.group[g]).c_str(), f_.mid, kWhite, 312, 6);
        int row = 0;
        for (int i = 0; i < kSpecCount; ++i) {
            if (kSpecs[i].group != g) continue;
            const Metric& m = r.m[static_cast<size_t>(i)];
            const int32_t y = 32 + row * 16;
            label(box_, kSpecs[i].name, f_.small, kWhite, 8, y);
            if (m.status == Status::Ok) {
                std::snprintf(b, sizeof b, "%s %s", format_value(kSpecs[i], m.value).c_str(), kSpecs[i].unit);
                label_right(box_, b, f_.small, kGrey, 262, y);
                label_right(box_, score_text(m.score).c_str(), f_.small, kWhite, 312, y);
            } else {
                const char* what = m.status == Status::Failed ? "FAILED" : m.status == Status::Skipped ? "skipped" : "not run";
                label_right(box_, what, f_.small, m.status == Status::Failed ? kDown : kGrey, 312, y);
            }
            ++row;
        }
        // one line of explanation under the rows: the first note there is
        for (int i = 0; i < kSpecCount && row < 7; ++i) {
            const Metric& m = r.m[static_cast<size_t>(i)];
            if (kSpecs[i].group != g || m.note.empty() || (g == GrpGpu && m.status == Status::Ok)) continue;
            for (const std::string& ln : wrap(ascii(std::string(kSpecs[i].name) + ": " + m.note), kCols)) {
                if (row >= 7) break;
                label(box_, ln.c_str(), f_.small, kFaint, 8, 34 + row * 16);
                ++row;
            }
            break;
        }
        if (g == GrpGpu && row < 7) label(box_, fit(ascii(r.ctx.gpu), kCols).c_str(), f_.small, kFaint, 8, 34 + row * 16);
        if (g == GrpStorage && row < 6) {
            label(box_, "Reads count 40% each, the one small", f_.small, kFaint, 8, 34 + row * 16);
            label(box_, "write 20% (it is the least steady).", f_.small, kFaint, 8, 34 + (row + 1) * 16);
        }
        if (g == GrpPanel && row < 6) {
            label(box_, r.ctx.on_panel ? "Drawn on the device's own screen." : "Drawn in the PC simulator's window.", f_.small, kFaint, 8, 34 + row * 16);
            label(box_, "Timed up to the framebuffer write.", f_.small, kFaint, 8, 34 + (row + 1) * 16);
            if (ref::kPanelIsPlaceholder && row < 5)
                label(box_, "Scored against off-screen numbers.", f_.small, kFaint, 8, 34 + (row + 2) * 16);
        }
        return;
    }
    const Context& c = r.ctx;
    if (detail_page_ == GrpCount) {
        text_pill(box_, "System", f_.small, kWhite, kInk, 4, 4, 20, 10);
        line(0, "Model", c.model.empty() ? "unknown" : c.model);
        line(1, "Kernel", c.kernel);
        std::snprintf(b, sizeof b, "%d cores, %s", c.cores, c.governor.empty() ? "no governor" : c.governor.c_str());
        line(2, "CPU", b);
        std::snprintf(b, sizeof b, "%ld MHz", c.max_khz / 1000);
        line(3, "Top clock", c.max_khz > 0 ? b : "unknown");
        std::snprintf(b, sizeof b, "%ld MB, %ld free", c.ram_mb, c.avail_mb);
        line(4, "RAM", b);
        std::snprintf(b, sizeof b, "%s %.1f GB", c.card.c_str(), c.card_gb);
        line(5, "Card", c.card.empty() && c.card_gb <= 0 ? "unknown" : b);
        if (c.temp_before >= 0) std::snprintf(b, sizeof b, "%.1f -> %.1f C", c.temp_before, c.temp_after);
        line(6, "Temperature", c.temp_before >= 0 ? b : "unknown");
        return;
    }
    text_pill(box_, "This run", f_.small, kWhite, kInk, 4, 4, 20, 10);
    const bool hot = c.throttled.size() > 2 && c.throttled != "0x0";
    line(0, "Throttling", c.throttled.empty() ? "unknown" : hot ? c.throttled + " (flags set)" : "0x0 (none)", hot ? kDown : kWhite);
    std::snprintf(b, sizeof b, "%.2f", c.load1);
    line(1, "Load before", c.load1 >= 0 ? b : "unknown");
    std::snprintf(b, sizeof b, "%.0f s", r.duration_s);
    line(2, "Took", b);
    line(3, "Card I/O", c.direct_io ? "direct (no cache)" : "CACHED: no O_DIRECT", c.direct_io ? kWhite : kDown);
    line(4, "RAM test", c.ram_scaled ? "smaller (low memory)" : "standard sizes", c.ram_scaled ? kDown : kWhite);
    line(5, "GPU", c.gpu.empty() ? "no GPU test" : c.gpu);
    line(6, "App", r.app + ", " + stamp(r.when, "%m-%d %H:%M"));
}

void BenchUI::render_history() {
    if (!box_) return;
    lv_obj_clean(box_);
    const int n = static_cast<int>(history_.size());
    if (n == 0) {
        label(box_, "No runs yet.", f_.small, kGrey, 8, 40);
        return;
    }
    double best = 0;
    for (const Result& h : history_) best = std::max(best, h.scores.overall);
    char b[64];
    std::snprintf(b, sizeof b, "Best %s   %d %s", score_text(best).c_str(), n, n == 1 ? "run" : "runs");
    label_right(box_, b, f_.small, kGrey, 312, 7);
    hist_sel_ = std::max(0, std::min(n - 1, hist_sel_));
    if (hist_sel_ < hist_top_) hist_top_ = hist_sel_;
    if (hist_sel_ >= hist_top_ + kHistRows) hist_top_ = hist_sel_ - kHistRows + 1;
    for (int k = 0; k < kHistRows && hist_top_ + k < n; ++k) {
        const int idx = n - 1 - (hist_top_ + k);                     // newest first
        const Result& h = history_[static_cast<size_t>(idx)];
        const bool sel = hist_top_ + k == hist_sel_;
        const int32_t y = 30 + k * 17;
        if (sel) pill(box_, 4, y, 312, 16, kWhite);
        label(box_, stamp(h.when, "%m-%d %H:%M").c_str(), f_.small, sel ? kInk : kWhite, 12, y + 1);
        label_right(box_, score_text(h.scores.overall).c_str(), f_.small, sel ? kInk : kWhite, 190, y + 1);
        if (idx > 0 && h.complete() && history_[static_cast<size_t>(idx - 1)].complete()) {
            const double prev = history_[static_cast<size_t>(idx - 1)].scores.overall, d = h.scores.overall / prev - 1.0;
            label_right(box_, percent_text(h.scores.overall, prev).c_str(), f_.small,
                        sel ? kInk : std::fabs(d) < 0.0005 ? kGrey : d > 0 ? kUp : kDown, 262, y + 1);
        }
        if (h.scores.overall >= best && best > 0) label_right(box_, "best", f_.small, sel ? kInk : kGrey, 306, y + 1);
    }
}

void BenchUI::render_share() {
    if (!box_) return;
    lv_obj_clean(box_);
    label(box_, "Device", f_.small, kGrey, 8, 2);
    label(box_, code_.c_str(), f_.small, kWhite, 72, 2);
    label_right(box_, ("score " + score_text(shown_.scores.overall)).c_str(), f_.small, kWhite, 312, 2);
    label(box_, "Name", f_.small, kGrey, 8, 18);
    label(box_, nick_.empty() ? "(none)" : nick_.c_str(), f_.small, nick_.empty() ? kGrey : kWhite, 72, 18);
    static const char* const kWhat[] = {"Sends the scores, the test numbers,", "the system details and a hash of", "this device's serial. Never the",
                                        "serial itself, MACs or the hostname."};
    for (int i = 0; i < 4; ++i) label(box_, kWhat[i], f_.small, kFaint, 8, 38 + i * 15);
    const uint32_t col = share_ == ShareState::Failed ? kDown : kWhite;
    const std::vector<std::string> lines = wrap(ascii(share_msg_), kCols);
    for (size_t i = 0; i < lines.size() && i < 2; ++i) label(box_, lines[i].c_str(), f_.small, col, 8, 100 + static_cast<int32_t>(i) * 15);
    // the hints change with the state: they live in the page, below the box
    for (uint32_t i = lv_obj_get_child_count(page_); i-- > 0;) {
        lv_obj_t* ch = lv_obj_get_child(page_, static_cast<int32_t>(i));
        if (ch != box_ && lv_obj_get_y(ch) >= 150) lv_obj_delete(ch);
    }
    if (share_ == ShareState::Done) hint_line({{"OK", "Top 10"}, {"ESC", "Back"}});
    else if (share_ == ShareState::Sending) hint_line({{"ESC", "Back"}});
    else hint_line({{"OK", "Send"}, {"N", "Name"}, {"ESC", "Back"}});
}

void BenchUI::render_entry() {
    if (!entry_lbl_) return;
    lv_label_set_text(entry_lbl_, (entry_ + "_").c_str());
    if (entry_note_) lv_label_set_text(entry_note_, fit(note_, kCols).c_str());
}

void BenchUI::render_board() {
    if (!box_) return;
    lv_obj_clean(box_);
    text_pill(box_, kBoardTitle[board_by_], f_.small, kWhite, kInk, 4, 4, 20, 10);
    if (board_total_ > 0) {
        char b[32];
        std::snprintf(b, sizeof b, "%d %s", board_total_, board_total_ == 1 ? "device" : "devices");
        label_right(box_, b, f_.small, kGrey, 312, 7);
    }
    if (rows_.empty()) {
        const std::string msg = board_loading_ ? "Loading..." : board_msg_.empty() ? "No results yet." : board_msg_;
        int row = 0;
        for (const std::string& ln : wrap(ascii(msg), kCols)) label(box_, ln.c_str(), f_.small, kGrey, 8, 40 + 16 * row++);
        return;
    }
    const int n = static_cast<int>(rows_.size());
    board_top_ = std::max(0, std::min(std::max(0, n - kBoardRows), board_top_));
    if (n > kBoardRows) {                                   // more than fits: up / down moves the list
        char b[48];
        std::snprintf(b, sizeof b, "%d-%d of %d", board_top_ + 1, board_top_ + kBoardRows, n);
        label(box_, b, f_.small, kFaint, 8, 152);
    }
    for (int k = 0; k < kBoardRows && board_top_ + k < n; ++k) {
        const BoardRow& r = rows_[static_cast<size_t>(board_top_ + k)];
        const bool mine = r.code == code_;
        const int32_t y = 29 + k * 15;
        if (mine) pill(box_, 4, y, 312, 15, kWhite);
        char b[16];
        std::snprintf(b, sizeof b, "#%d", r.rank);
        label(box_, b, f_.small, mine ? kInk : kGrey, 10, y);
        label(box_, fit(ascii(r.nick.empty() ? r.code : r.nick), 20).c_str(), f_.small, mine ? kInk : kWhite, 46, y);
        if (!r.nick.empty() && r.nick.size() <= 17) label_right(box_, r.code.c_str(), f_.small, mine ? kInk : kFaint, 262, y);
        label_right(box_, score_text(r.score).c_str(), f_.small, mine ? kInk : kWhite, 308, y);
    }
}

// ---------------------------------------------------------------- the run

void BenchUI::start_run() {
    if (phase_ != Phase::Idle) return;
    const std::string no = preflight();
    if (!no.empty()) { toast(no, 4000); return; }
    if (worker_.joinable()) worker_.join();
    run_ = Result();
    ctl_.cancel = false;
    ctl_.at(0, 0);
    core_done_ = false;
    run_began_ = now_s();
    phase_ = Phase::Core;
    show(Scr::Running);
    worker_ = std::thread([this] {
        read_context_before(run_.ctx, storage_dir_);
        run_cpu(run_, false, ctl_, scale_);
        run_cpu(run_, true, ctl_, scale_);
        run_ram(run_, ctl_, scale_);
        run_storage(run_, storage_dir_, ctl_, scale_);
        run_gpu(run_, ctl_, scale_);
        core_done_ = true;
    });
}

void BenchUI::cancel_run() {
    if (phase_ == Phase::Idle) return;
    ctl_.cancel = true;
}

void BenchUI::record_scene(int first_spec, int scene) {
    Metric& m = run_.m[static_cast<size_t>(first_spec + scene)];
    if (scene_->frames() < 1 || scene_->fps() <= 0) { m.status = Status::Failed; m.note = "no frames drawn"; }
    else if (!scene_->picture_ok()) { m.status = Status::Failed; m.note = "wrong picture"; }
    else { m.status = Status::Ok; m.value = scene_->fps(); }
}

// Called from the UI timer. The CPU, RAM, card and GPU tests run on a worker thread; the 2D tests
// must run here, on LVGL's own thread, so they are drawn a slice at a time between timer turns
// (only the time spent drawing is counted).
void BenchUI::run_tick() {
    if (phase_ == Phase::Idle) return;
    if (phase_ == Phase::Core) {
        render_running(false);
        if (!core_done_) return;
        if (worker_.joinable()) worker_.join();
        if (ctl_.cancelled()) { finish_run(true); return; }
        phase_ = Phase::OffScreen;
        scene_no_ = 0;
        scene_ = std::make_unique<gfx::Scene2D>(nullptr);
        scene_->begin(0);
        ctl_.at(spec_index("g2_fill"), 0);
        render_running(true);
        return;
    }
    if (ctl_.cancelled()) {
        scene_.reset();
        finish_run(true);
        return;
    }
    const bool panel = phase_ == Phase::Panel;
    const int first = spec_index(panel ? "gp_fill" : "g2_fill");
    const double target = kSpecs[first + scene_no_].seconds * scale_;
    scene_->run_for(0.10);
    ctl_.at(first + scene_no_, scene_->seconds() / target);
    if (!panel) render_running(false);
    if (scene_->seconds() < target) return;
    record_scene(first, scene_no_);
    if (++scene_no_ < gfx::SceneCount) {
        scene_->begin(scene_no_);
        return;
    }
    scene_.reset();
    if (!panel) {
        phase_ = Phase::Panel;
        scene_no_ = 0;
        scene_ = std::make_unique<gfx::Scene2D>(display_);
        scene_->begin(0);
        return;
    }
    finish_run(false);
}

void BenchUI::finish_run(bool cancelled) {
    phase_ = Phase::Idle;
    scene_.reset();
    lv_screen_load(root_);
    if (cancelled) {
        show(Scr::Home);
        toast("Cancelled: nothing was saved");
        return;
    }
#if USE_DESKTOP
    run_.ctx.on_panel = false;
#else
    run_.ctx.on_panel = true;
#endif
    read_context_after(run_.ctx);
    run_.when = static_cast<long>(std::time(nullptr));
    run_.duration_s = now_s() - run_began_;
    compute_scores(run_);
    if (run_.complete()) {
        append_history(run_);
        history_ = load_history();
    }
    shown_ = run_;
    shown_new_ = true;
    summary_back_ = Scr::Home;
    share_ = ShareState::Ready;
    share_msg_.clear();
    show(Scr::Summary);
}

// ---------------------------------------------------------------- the board

void BenchUI::load_board() {
    rows_.clear();
    board_top_ = 0;
    board_total_ = 0;
    board_msg_.clear();
    if (board_->server().empty()) {
        board_loading_ = false;
        board_msg_ = "No board server is set on this device.";
    } else {
        board_loading_ = true;
        board_->top(kBoardBy[board_by_], 10);
    }
    if (scr_ == Scr::Board) render_board();
}

void BenchUI::on_board(const BoardAnswer& a) {
    const velvet::J j = velvet::json_parse(a.body);
    const std::string err = ascii(j["error"].s);
    if (a.kind == BoardAnswer::Submit) {
        if (share_ != ShareState::Sending) return;
        if (a.http == 200 || a.http == 201) {
            share_ = ShareState::Done;
            char b[80];
            std::snprintf(b, sizeof b, "Rank %d of %d%s", static_cast<int>(j["rank"].n), static_cast<int>(j["of"].n),
                          j["best"].b ? "  (your best)" : "");
            share_msg_ = b;
        } else {
            share_ = ShareState::Failed;
            share_msg_ = a.http == 0 ? "Can't reach the board" : a.http == 404 ? "The board isn't available yet" : err.empty() ? "The board said no" : err;
        }
        if (scr_ == Scr::Share) render_share();
        return;
    }
    board_loading_ = false;
    rows_.clear();
    if (a.http == 200 && j["rows"].t == velvet::J::Arr) {
        board_total_ = static_cast<int>(j["total"].n);
        for (const velvet::J& r : j["rows"].a) {
            BoardRow row;
            row.rank = static_cast<int>(r["rank"].n);
            row.code = ascii(r["code"].s).substr(0, 9);
            row.nick = ascii(r["nick"].s).substr(0, 20);
            row.score = r[kBoardBy[board_by_]].n;
            row.gpu = r["gpu"].b;
            rows_.push_back(row);
        }
    } else {
        board_msg_ = a.http == 0 ? "Can't reach the board." : a.http == 404 ? "The board isn't available yet." : err.empty() ? "The board said no." : err;
    }
    if (scr_ == Scr::Board) render_board();
}

// ---------------------------------------------------------------- keys

bool BenchUI::handle_key(uint32_t key, bool long_pressed) {
    if (long_pressed) {
        if (key == LV_KEY_ESC && quit_) {                // hold ESC: back to the launcher (a run is dropped first)
            cancel_run();
            quit_(quit_user_);
        }
        return true;
    }
    if (phase_ != Phase::Idle) {                         // a run is on: only ESC does anything
        if (key == LV_KEY_ESC) {
            cancel_run();
            if (run_test_) lv_label_set_text(run_test_, "Stopping...");
        }
        return true;
    }
    switch (scr_) {
        case Scr::Splash:
            splash_until_ = 1;
            break;
        case Scr::Home:
            if (key == LV_KEY_ESC) quit_hint(true);
            else if (is_up(key)) { menu_sel_ = (menu_sel_ + 4) % 5; render_home(); }
            else if (is_down(key)) { menu_sel_ = (menu_sel_ + 1) % 5; render_home(); }
            else if (is_enter(key)) {
                switch (menu_sel_) {
                    case 0: start_run(); break;
                    case 1:
                        if (history_.empty()) { toast("No result yet: run the benchmark"); break; }
                        shown_ = history_.back();
                        shown_new_ = false;
                        summary_back_ = Scr::Home;
                        share_ = ShareState::Ready;
                        share_msg_.clear();
                        show(Scr::Summary);
                        break;
                    case 2: hist_sel_ = hist_top_ = 0; show(Scr::History); break;
                    case 3: board_by_ = 0; show(Scr::Board); load_board(); break;
                    default: about_page_ = 0; show(Scr::About); break;
                }
            }
            break;
        case Scr::Summary:
            if (key == LV_KEY_ESC) show(summary_back_);
            else if (is_right(key) || is_down(key)) { detail_page_ = 0; show(Scr::Details); }
            else if (is_left(key)) { detail_page_ = kDetailPages - 1; show(Scr::Details); }
            else if (is_enter(key) && shown_.complete()) show(Scr::Share);
            break;
        case Scr::Details:
            if (key == LV_KEY_ESC) show(Scr::Summary);
            else if (is_right(key) || is_down(key)) { detail_page_ = (detail_page_ + 1) % kDetailPages; render_details(); }
            else if (is_left(key) || is_up(key)) { detail_page_ = (detail_page_ + kDetailPages - 1) % kDetailPages; render_details(); }
            break;
        case Scr::History:
            if (key == LV_KEY_ESC) show(Scr::Home);
            else if (is_up(key)) { --hist_sel_; render_history(); }
            else if (is_down(key)) { ++hist_sel_; render_history(); }
            else if (is_enter(key) && !history_.empty()) {
                shown_ = history_[history_.size() - 1 - static_cast<size_t>(hist_sel_)];
                shown_new_ = false;
                summary_back_ = Scr::History;
                share_ = ShareState::Ready;
                share_msg_.clear();
                show(Scr::Summary);
            }
            break;
        case Scr::Share:
            if (key == LV_KEY_ESC) show(Scr::Summary);
            else if ((key == 'n' || key == 'N') && share_ != ShareState::Sending && share_ != ShareState::Done) {
                entry_ = nick_;
                note_.clear();
                show(Scr::Nick);
            } else if (is_enter(key)) {
                if (share_ == ShareState::Done) { board_by_ = 0; show(Scr::Board); load_board(); }
                else if (share_ == ShareState::Sending) break;
                else if (board_->server().empty()) { share_ = ShareState::Failed; share_msg_ = "No board server is set"; render_share(); }
                else {
                    share_ = ShareState::Sending;
                    share_msg_ = "Sending...";
                    board_->submit(to_json(shown_, device_id_, nick_));
                    render_share();
                }
            }
            break;
        case Scr::Nick:
            if (key == LV_KEY_ESC) show(Scr::Share);
            else if (is_enter(key)) {
                if (!nick_ok(entry_)) { note_ = "3 to 20 characters, or empty"; render_entry(); }
                else { nick_ = entry_; save_nick(nick_); show(Scr::Share); }
            } else if (key == LV_KEY_BACKSPACE || key == LV_KEY_DEL) {
                if (!entry_.empty()) entry_.pop_back();
                note_.clear();
                render_entry();
            } else if (key >= 32 && key < 127) {
                const char c = static_cast<char>(std::tolower(static_cast<int>(key)));
                if (((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_') && entry_.size() < 20) entry_ += c;
                note_.clear();
                render_entry();
            }
            break;
        case Scr::Board:
            if (key == LV_KEY_ESC) show(Scr::Home);
            else if (is_right(key)) { board_by_ = (board_by_ + 1) % 5; load_board(); }
            else if (is_left(key)) { board_by_ = (board_by_ + 4) % 5; load_board(); }
            else if (is_down(key)) { ++board_top_; render_board(); }
            else if (is_up(key)) { --board_top_; render_board(); }
            break;
        case Scr::About:
            if (key == LV_KEY_ESC) { show(Scr::Home); break; }
            if (is_right(key) || is_down(key) || is_enter(key)) about_page_ = (about_page_ + 1) % 3;
            else if (is_left(key) || is_up(key)) about_page_ = (about_page_ + 2) % 3;
            show(Scr::About);
            break;
        default: break;
    }
    return true;
}

void BenchUI::handle_key_release(uint32_t key) {
    if (key == LV_KEY_ESC) quit_hint(false);
}

// ALT on the home screen opens the credits (as ALT does in the other Optic apps).
void BenchUI::mod_tap(int which) {
    if (which == 5 && scr_ == Scr::Home && phase_ == Phase::Idle) { about_page_ = 0; show(Scr::About); }
}

void BenchUI::tick_cb(lv_timer_t* t) {
    auto* self = static_cast<BenchUI*>(lv_timer_get_user_data(t));
    BoardAnswer a;
    while (self->board_->take(a)) self->on_board(a);
    if (self->toast_ && self->toast_until_ && lv_tick_get() > self->toast_until_) {
        lv_obj_add_flag(self->toast_, LV_OBJ_FLAG_HIDDEN);
        self->toast_until_ = 0;
    }
    if (self->scr_ == Scr::Splash && lv_tick_get() >= self->splash_until_) self->show(Scr::Home);
    self->run_tick();
}

// ---------------------------------------------------------------- scripted screenshots (PC testing)

void BenchUI::save_screen(const std::string& path) {
    lv_draw_buf_t* snap = lv_snapshot_take(lv_screen_active(), LV_COLOR_FORMAT_ARGB8888);
    lv_draw_buf_t* top = snap ? lv_snapshot_take(lv_layer_top(), LV_COLOR_FORMAT_ARGB8888) : nullptr;
    if (top && top->header.w == snap->header.w && top->header.h == snap->header.h) {
        for (uint32_t y = 0; y < snap->header.h; ++y) {
            auto* d = reinterpret_cast<uint8_t*>(snap->data) + y * snap->header.stride;
            const auto* s = reinterpret_cast<const uint8_t*>(top->data) + y * top->header.stride;
            for (uint32_t x = 0; x < snap->header.w; ++x) {
                const uint32_t al = s[x * 4 + 3];
                for (int c = 0; c < 3; ++c) d[x * 4 + c] = static_cast<uint8_t>((s[x * 4 + c] * al + d[x * 4 + c] * (255 - al)) / 255);
            }
        }
    }
    if (top) lv_draw_buf_destroy(top);
    if (snap) {
        std::printf("[bench] shot %s %s\n", path.c_str(), write_png(path, snap) ? "ok" : "FAILED");
        lv_draw_buf_destroy(snap);
    }
}

// OPTIC_BENCH_SHOTS=<dir> walks every screen and saves a picture of each, then quits. It runs the
// benchmark for real (set OPTIC_BENCH_QUICK=0.1 to shorten every test) and, with OPTIC_BENCH_SERVER
// pointing at a test server, shares the result. OPTIC_BENCH_OPEN=<name> instead opens one screen
// (home summary details<N> history share shared board about about2 about3 running) and saves open-<name>.png.
void BenchUI::start_autoshot(const std::string& dir) {
    shot_dir_ = dir;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    auto key = [this](uint32_t k) { return [this, k] { handle_key(k, false); }; };
    auto on = [this](Scr s) { return [this, s] { return scr_ == s && phase_ == Phase::Idle; }; };
    const auto nothing = [] {};
    script_.clear();
    if (const char* open = std::getenv("OPTIC_BENCH_OPEN"); open && *open) {
        const std::string which = open;
        script_.push_back({nullptr, on(Scr::Home), [this, which] {
            if (!history_.empty()) { shown_ = history_.back(); shown_new_ = false; }
            if (which == "summary") show(Scr::Summary);
            else if (which.rfind("details", 0) == 0) { detail_page_ = std::atoi(which.c_str() + 7) % kDetailPages; show(Scr::Details); }
            else if (which == "history") show(Scr::History);
            else if (which == "share") show(Scr::Share);
            else if (which == "shared") { show(Scr::Share); handle_key(LV_KEY_ENTER, false); }
            else if (which == "board") { show(Scr::Board); load_board(); }
            else if (which.rfind("about", 0) == 0) { about_page_ = std::max(0, std::atoi(which.c_str() + 5) - 1) % 3; show(Scr::About); }
            else if (which == "running") start_run();
        }});
        script_.push_back({nullptr, [this] { return !board_loading_ && share_ != ShareState::Sending; }, nothing});
        static std::string name;
        name = "open-" + which;
        script_.push_back({name.c_str(), nullptr, [this] { cancel_run(); }});
        script_.push_back({nullptr, [this] { return phase_ == Phase::Idle; }, nothing});
    } else {
        script_ = {
            {"01-splash", nullptr, nothing},
            {"02-home", on(Scr::Home), key(LV_KEY_ESC)},
            {"03-home-hold-to-quit", nullptr, [this] { handle_key_release(LV_KEY_ESC); }},
            // a run that is cancelled
            {nullptr, nullptr, key(LV_KEY_ENTER)},
            {"04-running", [this] { return phase_ == Phase::Core && ctl_.spec.load() >= 1; }, key(LV_KEY_ESC)},
            {"05-cancelled", on(Scr::Home), nothing},
            // the whole run
            {nullptr, [this] { return !toast_until_; }, key(LV_KEY_ENTER)},
            {"06-running-multi", [this] { return phase_ == Phase::Core && ctl_.spec.load() >= 7; }, nothing},
            {"07-running-2d", [this] { return phase_ == Phase::OffScreen && scene_no_ >= 1; }, nothing},
            {"08-panel-fills", [this] { return phase_ == Phase::Panel && scene_no_ == 0 && scene_ && scene_->frames() > 3; }, nothing},
            {"09-panel-text", [this] { return phase_ == Phase::Panel && scene_no_ == 1 && scene_ && scene_->frames() > 3; }, nothing},
            {"10-panel-images", [this] { return phase_ == Phase::Panel && scene_no_ == 2 && scene_ && scene_->frames() > 3; }, nothing},
            {"11-panel-alpha", [this] { return phase_ == Phase::Panel && scene_no_ == 3 && scene_ && scene_->frames() > 3; }, nothing},
            {"12-summary", on(Scr::Summary), key(LV_KEY_RIGHT)},
            {"13-details-cpu-single", on(Scr::Details), key(LV_KEY_RIGHT)},
            {"14-details-cpu-multi", nullptr, key(LV_KEY_RIGHT)},
            {"15-details-ram", nullptr, key(LV_KEY_RIGHT)},
            {"16-details-storage", nullptr, key(LV_KEY_RIGHT)},
            {"17-details-2d", nullptr, key(LV_KEY_RIGHT)},
            {"18-details-panel", nullptr, key(LV_KEY_RIGHT)},
            {"19-details-gpu", nullptr, key(LV_KEY_RIGHT)},
            {"20-details-system", nullptr, key(LV_KEY_RIGHT)},
            {"21-details-run", nullptr, key(LV_KEY_ESC)},
            {nullptr, on(Scr::Summary), key(LV_KEY_ENTER)},
            {"22-share", on(Scr::Share), key('n')},
            {nullptr, on(Scr::Nick), [this] { entry_.clear(); for (const char* c = "Te"; *c; ++c) handle_key(static_cast<uint32_t>(*c), false); handle_key(LV_KEY_ENTER, false); }},
            {"23-name-too-short", nullptr, [this] { for (const char* c = "ster_01"; *c; ++c) handle_key(static_cast<uint32_t>(*c), false); }},
            {"24-name", nullptr, key(LV_KEY_ENTER)},
            {"25-share-named", on(Scr::Share), key(LV_KEY_ENTER)},
            {"26-shared", [this] { return share_ == ShareState::Done || share_ == ShareState::Failed; },
             [this] {          // on to the board: from here if the result was taken, else from the home screen
                 if (share_ == ShareState::Done) { handle_key(LV_KEY_ENTER, false); return; }
                 show(Scr::Home);
                 menu_sel_ = 3;
                 handle_key(LV_KEY_ENTER, false);
             }},
            {"27-board", [this] { return scr_ != Scr::Board || !board_loading_; }, [this] { if (scr_ == Scr::Board) handle_key(LV_KEY_RIGHT, false); }},
            {"28-board-cpu", [this] { return scr_ != Scr::Board || !board_loading_; }, [this] { show(Scr::Home); menu_sel_ = 2; render_home(); }},
            {"29-home-history", nullptr, key(LV_KEY_ENTER)},
            {"30-history", on(Scr::History), key(LV_KEY_ENTER)},
            {"31-past-result", on(Scr::Summary), [this] { show(Scr::Home); menu_sel_ = 4; render_home(); handle_key(LV_KEY_ENTER, false); }},
            {"32-about", on(Scr::About), key(LV_KEY_RIGHT)},
            {"33-about-id", nullptr, key(LV_KEY_RIGHT)},
            {"34-about-graphics", nullptr, key(LV_KEY_ESC)},
        };
    }
    shot_step_ = 0;
    shot_wait_since_ = lv_tick_get();
    shot_timer_ = lv_timer_create(shot_cb, 250, this);
}

void BenchUI::shot_cb(lv_timer_t* t) {
    auto* self = static_cast<BenchUI*>(lv_timer_get_user_data(t));
    if (self->shot_step_ >= self->script_.size()) {
        lv_timer_delete(t);
        self->shot_timer_ = nullptr;
        if (self->quit_) self->quit_(self->quit_user_);
        return;
    }
    const Step& cur = self->script_[self->shot_step_];
    if (cur.ready && !cur.ready()) {
        if (lv_tick_elaps(self->shot_wait_since_) > 240000) {
            std::printf("[bench] shot script stuck at step %zu (%s)\n", self->shot_step_, cur.shot ? cur.shot : "-");
            self->shot_step_ = self->script_.size();
        }
        return;
    }
    if (cur.shot) self->save_screen(self->shot_dir_ + "/" + cur.shot + ".png");
    if (cur.act) cur.act();
    ++self->shot_step_;
    self->shot_wait_since_ = lv_tick_get();
}

}  // namespace bench
