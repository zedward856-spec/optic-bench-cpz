// Optic Bench: the whole app's screen logic (320x170, keys only), in the Optic look.
#pragma once

#include "../../bench/bench.h"
#include "../../bench/board.h"
#include "lvgl.h"

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace gfx { class Scene2D; }

namespace bench {

class BenchUI {
public:
    using QuitFn = void (*)(void* user);
    BenchUI(QuitFn quit, void* quit_user, lv_display_t* display);
    ~BenchUI();
    void build();
    bool handle_key(uint32_t key, bool long_pressed);
    void handle_key_release(uint32_t key);
    void mod_tap(int which);
    void start_autoshot(const std::string& dir);

private:
    enum class Scr { Splash, Home, Running, Summary, Details, History, Share, Nick, Board, About };
    enum class Phase { Idle, Core, OffScreen, Panel };
    enum class ShareState { Ready, Sending, Done, Failed };
    struct BoardRow { int rank{0}; std::string code, nick; double score{0}; bool gpu{false}; };
    struct Step { const char* shot; std::function<bool()> ready; std::function<void()> act; };

    void show(Scr s);
    void chrome(const char* title);
    void hint_line(const std::vector<std::pair<const char*, const char*>>& items);
    void toast(const std::string& text, uint32_t ms = 2600);
    void quit_hint(bool on);
    void render_home();
    void render_running(bool force);
    void render_details();
    void render_history();
    void render_share();
    void render_board();
    void render_entry();
    void start_run();
    void cancel_run();
    void run_tick();
    void finish_run(bool cancelled);
    void record_scene(int group_first_spec, int scene);
    void on_board(const BoardAnswer& a);
    void load_board();
    void save_screen(const std::string& path);
    const Result* last_other(const Result& r) const;
    const Result* best_other(const Result& r) const;
    static void tick_cb(lv_timer_t* t);
    static void shot_cb(lv_timer_t* t);

    QuitFn quit_;
    void* quit_user_;
    lv_display_t* display_;
    struct { lv_font_t* big{}; lv_font_t* mid{}; lv_font_t* small{}; } f_;
    lv_obj_t* root_{};
    lv_obj_t* page_{};
    lv_obj_t* box_{};            // the screen's list area, redrawn by the render_ functions
    lv_obj_t* art_{};            // a custom-drawn area (splash, summary score, about)
    lv_obj_t* quit_bar_{};
    lv_obj_t* toast_{};
    lv_obj_t* toast_lbl_{};
    uint32_t toast_until_{0};
    lv_timer_t* timer_{};
    Scr scr_{Scr::Splash};
    uint32_t splash_until_{0};

    int menu_sel_{0};
    std::vector<Result> history_;
    Result shown_;               // the result on the Summary / Details / Share screens
    bool shown_new_{false};      // it is the run just made
    Scr summary_back_{Scr::Home};
    int detail_page_{0};
    int hist_sel_{0}, hist_top_{0};
    int about_page_{0};

    // the run
    Phase phase_{Phase::Idle};
    Control ctl_;
    Result run_;
    std::thread worker_;
    std::atomic<bool> core_done_{false};
    std::unique_ptr<gfx::Scene2D> scene_;
    int scene_no_{0};
    double run_began_{0};
    double scale_{1.0};
    std::string storage_dir_;
    uint32_t progress_drawn_{0};
    lv_obj_t* run_title_{};
    lv_obj_t* run_test_{};
    lv_obj_t* run_bar_{};
    lv_obj_t* run_all_{};
    lv_obj_t* run_left_{};
    lv_obj_t* run_count_{};

    // the board
    std::unique_ptr<Board> board_;
    std::string device_id_, code_, nick_, entry_, note_;
    lv_obj_t* entry_lbl_{};
    lv_obj_t* entry_note_{};
    ShareState share_{ShareState::Ready};
    std::string share_msg_;
    std::vector<BoardRow> rows_;
    int board_by_{0}, board_top_{0}, board_total_{0};
    bool board_loading_{false};
    std::string board_msg_;

    // scripted screenshots
    std::string shot_dir_;
    std::vector<Step> script_;
    size_t shot_step_{0};
    uint32_t shot_wait_since_{0};
    lv_timer_t* shot_timer_{};
};

}  // namespace bench
