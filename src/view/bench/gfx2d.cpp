#include "gfx2d.h"

#include "../../bench/bench.h"

#include <cstdio>
#include <cstring>

extern "C" {
extern const lv_font_t velvet_ter_b14;
extern const lv_font_t velvet_ter_b18;
}

namespace gfx {

namespace {

constexpr int32_t kW = 320, kH = 170;
constexpr uint32_t kMarker = 0xFF8040;       // the check square's colour: exact in RGB565 too

lv_obj_t* bare(lv_obj_t* parent) {
    lv_obj_t* o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}
lv_obj_t* box(lv_obj_t* parent, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t col, int32_t radius, lv_opa_t opa = LV_OPA_COVER) {
    lv_obj_t* o = bare(parent);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, lv_color_hex(col), 0);
    lv_obj_set_style_bg_opa(o, opa, 0);
    lv_obj_set_style_radius(o, radius, 0);
    return o;
}

// a picture made by formula: a "photo" (opaque) or a soft round sprite (with alpha)
lv_draw_buf_t* picture(int32_t w, int32_t h, bool alpha, uint32_t seed) {
    lv_draw_buf_t* b = lv_draw_buf_create(static_cast<uint32_t>(w), static_cast<uint32_t>(h),
                                          alpha ? LV_COLOR_FORMAT_ARGB8888 : LV_COLOR_FORMAT_XRGB8888, 0);
    if (!b) return nullptr;
    for (int32_t y = 0; y < h; ++y) {
        auto* row = static_cast<uint8_t*>(b->data) + static_cast<uint32_t>(y) * b->header.stride;
        for (int32_t x = 0; x < w; ++x) {
            const uint32_t v = static_cast<uint32_t>(x * 7 + y * 13) + seed * 31;
            row[x * 4 + 0] = static_cast<uint8_t>(64 + ((v * 3) & 127));                            // B
            row[x * 4 + 1] = static_cast<uint8_t>((x * 255 / w) ^ static_cast<int32_t>(seed * 40));  // G
            row[x * 4 + 2] = static_cast<uint8_t>(y * 255 / h);                                     // R
            uint8_t a = 255;
            if (alpha) {
                const int32_t dx = x * 2 - w, dy = y * 2 - h, d = dx * dx + dy * dy, r2 = w * w;
                a = d >= r2 ? 0 : static_cast<uint8_t>(255 - d * 255 / r2);
            }
            row[x * 4 + 3] = a;
        }
    }
    return b;
}

void flush_to_shadow(lv_display_t* d, const lv_area_t* area, uint8_t* px) {
    auto* shadow = static_cast<std::vector<uint16_t>*>(lv_display_get_user_data(d));
    const int32_t w = area->x2 - area->x1 + 1;
    for (int32_t y = area->y1; y <= area->y2; ++y) {
        std::memcpy(shadow->data() + y * kW + area->x1, px, static_cast<size_t>(w) * 2);
        px += static_cast<size_t>(w) * 2;
    }
    lv_display_flush_ready(d);
}

uint32_t hue(long n) {
    const lv_color_t c = lv_color_hsv_to_rgb(static_cast<uint16_t>((n * 37) % 360), 70, 100);
    return (static_cast<uint32_t>(c.red) << 16) | (static_cast<uint32_t>(c.green) << 8) | c.blue;
}

}  // namespace

Scene2D::Scene2D(lv_display_t* target) : disp_(target) {
    if (target) return;
    lv_display_t* was = lv_display_get_default();
    own_ = lv_display_create(kW, kH);
    lv_display_set_color_format(own_, LV_COLOR_FORMAT_RGB565);
    draw_buf_.assign(static_cast<size_t>(kW) * 60 * 2, 0);
    shadow_.assign(static_cast<size_t>(kW) * kH, 0);
    lv_display_set_buffers(own_, draw_buf_.data(), nullptr, static_cast<uint32_t>(draw_buf_.size()), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_user_data(own_, &shadow_);
    lv_display_set_flush_cb(own_, flush_to_shadow);
    if (lv_timer_t* t = lv_display_get_refr_timer(own_)) lv_timer_pause(t);   // it draws only when we say so
    if (was) lv_display_set_default(was);
    disp_ = own_;
}

Scene2D::~Scene2D() {
    end();
    if (own_) {
        lv_display_t* was = lv_display_get_default();
        lv_display_delete(own_);
        if (was && was != own_) lv_display_set_default(was);
    }
}

void Scene2D::begin(int scene) {
    end();
    scene_ = scene;
    frames_ = 0;
    spent_ = 0;
    lv_display_t* was = lv_display_get_default();
    lv_display_set_default(disp_);
    before_ = lv_display_get_screen_active(disp_);
    screen_ = lv_obj_create(nullptr);
    lv_obj_remove_style_all(screen_);
    lv_obj_remove_flag(screen_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(screen_, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(screen_, LV_OPA_COVER, 0);
    const auto* small = &velvet_ter_b14;
    switch (scene) {
        case SceneFills:
            // what the app's screens are made of: pills and cards, opaque
            for (int i = 0; i < 48; ++i) {
                const int32_t w = 30 + (i * 17) % 90, h = 12 + (i * 7) % 28;
                items_.push_back(box(screen_, 0, 0, w, h, hue(i), i % 3 == 0 ? 0 : i % 3 == 1 ? h / 2 : 8));
            }
            break;
        case SceneText: {
            // a full page of the 8x14 bitmap font under a headline and a title pill, as a list
            // or chat screen has
            lv_obj_t* title = box(screen_, 212, 2, 104, 20, 0xffffff, 10);
            lv_obj_t* tl = lv_label_create(title);
            lv_label_set_text(tl, "Text test");
            lv_obj_set_style_text_font(tl, small, 0);
            lv_obj_set_style_text_color(tl, lv_color_hex(0x000000), 0);
            lv_obj_set_pos(tl, 16, 3);
            for (int i = 0; i < 11; ++i) {
                lv_obj_t* l = lv_label_create(screen_);
                lv_obj_set_style_text_font(l, i == 0 ? &velvet_ter_b18 : small, 0);
                lv_obj_set_style_text_color(l, lv_color_hex(i % 2 ? 0x999999 : 0xffffff), 0);
                lv_obj_set_pos(l, 8, i == 0 ? 3 : 10 + i * 14);
                lv_label_set_text(l, "");
                items_.push_back(l);
            }
            break;
        }
        case SceneImages:
            // photos and thumbnails: plain copies of ARGB pictures, no scaling (apps scale beforehand)
            pictures_.push_back(picture(160, 120, false, 1));
            pictures_.push_back(picture(100, 62, false, 2));
            pictures_.push_back(picture(48, 48, true, 3));
            for (int i = 0; i < 14; ++i) {
                lv_obj_t* im = lv_image_create(screen_);
                lv_draw_buf_t* p = pictures_[static_cast<size_t>(i < 2 ? 0 : i < 8 ? 1 : 2)];
                if (p) lv_image_set_src(im, p);
                items_.push_back(im);
            }
            break;
        case SceneAlpha:
            // see-through layers: tinted cards over a photo, soft sprites, faded text
            pictures_.push_back(picture(160, 120, false, 5));
            pictures_.push_back(picture(64, 64, true, 6));
            {
                lv_obj_t* im = lv_image_create(screen_);
                if (pictures_[0]) lv_image_set_src(im, pictures_[0]);
                lv_obj_set_pos(im, 80, 25);
            }
            for (int i = 0; i < 20; ++i) {
                const int32_t w = 50 + (i * 23) % 100, h = 24 + (i * 11) % 50;
                items_.push_back(box(screen_, 0, 0, w, h, hue(i * 3), i % 2 ? h / 2 : 10, static_cast<lv_opa_t>(90 + (i * 9) % 110)));
            }
            for (int i = 0; i < 6; ++i) {
                lv_obj_t* im = lv_image_create(screen_);
                if (pictures_[1]) lv_image_set_src(im, pictures_[1]);
                lv_obj_set_style_image_opa(im, static_cast<lv_opa_t>(120 + i * 20), 0);
                items_.push_back(im);
            }
            for (int i = 0; i < 4; ++i) {
                lv_obj_t* l = lv_label_create(screen_);
                lv_obj_set_style_text_font(l, &velvet_ter_b18, 0);
                lv_obj_set_style_text_color(l, lv_color_hex(0xffffff), 0);
                lv_obj_set_style_text_opa(l, static_cast<lv_opa_t>(100 + i * 40), 0);
                lv_label_set_text(l, "Alpha blending 0123456789");
                items_.push_back(l);
            }
            break;
        default: break;
    }
    // the check square: always on top, in the corner
    box(screen_, 0, 0, 6, 6, kMarker, 0);
    lv_screen_load(screen_);
    lv_obj_update_layout(screen_);            // sizes are fixed from here on
    if (was) lv_display_set_default(was);
    animate(0);
}

void Scene2D::animate(long f) {
    auto tri = [](long v, long span) {              // a bounce between 0 and span
        if (span <= 0) return static_cast<int32_t>(0);
        const long m = v % (2 * span);
        return static_cast<int32_t>(m < span ? m : 2 * span - m);
    };
    const size_t n = items_.size();
    switch (scene_) {
        case SceneFills:
            for (size_t i = 0; i < n; ++i) {
                lv_obj_t* o = items_[i];
                const long k = static_cast<long>(i);
                lv_obj_set_pos(o, tri(f * (2 + k % 5) + k * 31, kW - lv_obj_get_width(o)), tri(f * (1 + k % 3) + k * 17, kH - lv_obj_get_height(o)));
                if ((f + k) % 8 == 0) lv_obj_set_style_bg_color(o, lv_color_hex(hue(f / 8 + k)), 0);
            }
            break;
        case SceneText:
            for (size_t i = 0; i < n; ++i) {
                char line[40];
                const long k = f + static_cast<long>(i) * 7;
                if (i == 0) std::snprintf(line, sizeof line, "Frame %06ld  %04ld", f, (f * 7) % 10000);
                else {
                    for (int c = 0; c < 38; ++c) line[c] = static_cast<char>(33 + (k * 3 + c * (static_cast<long>(i) + 1)) % 94);
                    line[38] = 0;
                }
                lv_label_set_text(items_[i], line);
            }
            break;
        case SceneImages:
            for (size_t i = 0; i < n; ++i) {
                const long k = static_cast<long>(i);
                const int32_t w = i < 2 ? 160 : i < 8 ? 100 : 48, h = i < 2 ? 120 : i < 8 ? 62 : 48;
                lv_obj_set_pos(items_[i], tri(f * (1 + k % 4) + k * 29, kW - w), tri(f * (1 + k % 2) + k * 13, kH - h));
            }
            break;
        case SceneAlpha:
            for (size_t i = 0; i < n; ++i) {
                lv_obj_t* o = items_[i];
                const long k = static_cast<long>(i);
                const int32_t w = lv_obj_get_width(o), h = lv_obj_get_height(o);
                lv_obj_set_pos(o, tri(f * (1 + k % 4) + k * 41, kW - w > 0 ? kW - w : 1), tri(f * (1 + k % 3) + k * 19, kH - h > 0 ? kH - h : 1));
            }
            break;
        default: break;
    }
}

void Scene2D::run_for(double seconds) {
    if (!screen_) return;
    const double t0 = bench::now_s();
    for (;;) {
        const double s = bench::now_s();
        animate(frames_ + 1);
        lv_obj_invalidate(screen_);          // a whole frame every time, as a moving screen needs
        lv_refr_now(disp_);
        const double e = bench::now_s();
        spent_ += e - s;
        ++frames_;
        if (e - t0 >= seconds) break;
    }
}

bool Scene2D::picture_ok() const {
    if (!own_ || shadow_.empty()) return true;
    const lv_color_t m = lv_color_hex(kMarker);
    const uint16_t want = static_cast<uint16_t>(((m.red >> 3) << 11) | ((m.green >> 2) << 5) | (m.blue >> 3));
    if (shadow_[2 * kW + 2] != want) return false;
    int distinct = 0;
    uint16_t seen[16] = {0};
    for (size_t i = 0; i < shadow_.size() && distinct < 16; i += 97) {
        bool had = false;
        for (int k = 0; k < distinct; ++k) had = had || seen[k] == shadow_[i];
        if (!had) seen[distinct++] = shadow_[i];
    }
    return distinct >= 2;
}

void Scene2D::end() {
    if (!screen_) return;
    lv_display_t* was = lv_display_get_default();
    lv_display_set_default(disp_);
    if (before_ && before_ != screen_) lv_screen_load(before_);
    lv_obj_delete(screen_);
    if (was) lv_display_set_default(was);
    screen_ = nullptr;
    before_ = nullptr;
    items_.clear();
    for (lv_draw_buf_t* p : pictures_)
        if (p) lv_draw_buf_destroy(p);
    pictures_.clear();
    scene_ = -1;
}

}  // namespace gfx
