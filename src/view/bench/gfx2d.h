// The 2D drawing test: LVGL scenes drawn the way apps on the CardputerZero draw (widgets on a
// screen, the software renderer, the bitmap font), timed frame by frame.
#pragma once

#include "lvgl.h"

#include <vector>

namespace gfx {

enum { SceneFills, SceneText, SceneImages, SceneAlpha, SceneCount };

class Scene2D {
public:
    // target == nullptr: an off-screen display with the panel's size (320x170), colour format
    // (RGB565) and the same partial 60-line draw buffer the framebuffer driver uses; "flushing"
    // copies into ordinary memory. Otherwise the scene is drawn on `target`, the real screen.
    explicit Scene2D(lv_display_t* target);
    ~Scene2D();
    Scene2D(const Scene2D&) = delete;
    Scene2D& operator=(const Scene2D&) = delete;

    void begin(int scene);            // builds the scene; the totals start at zero
    void run_for(double seconds);     // draws whole frames for about this long
    void end();                       // takes the scene away (and gives the screen back)
    long frames() const { return frames_; }
    double seconds() const { return spent_; }
    double fps() const { return spent_ > 0 ? static_cast<double>(frames_) / spent_ : 0; }
    // off-screen only: the marker square every scene draws came out in exactly its colour, and
    // the picture is not one flat colour
    bool picture_ok() const;
    bool offscreen() const { return own_ != nullptr; }

private:
    void animate(long frame);
    lv_display_t* disp_{nullptr};
    lv_display_t* own_{nullptr};
    lv_obj_t* screen_{nullptr};
    lv_obj_t* before_{nullptr};       // the screen that was showing on the real display
    std::vector<lv_obj_t*> items_;
    std::vector<lv_draw_buf_t*> pictures_;
    std::vector<uint8_t> draw_buf_;
    std::vector<uint16_t> shadow_;    // the off-screen "panel"
    int scene_{-1};
    long frames_{0};
    double spent_{0};
};

}  // namespace gfx
