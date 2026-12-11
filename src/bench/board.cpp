#include "board.h"

#include "bench.h"

#include <cctype>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <mutex>
#include <thread>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace bench {

namespace {

std::string config_dir() {
    const char* h = std::getenv("HOME");
    const std::string home = h && *h ? h : "/tmp";
    mkdir((home + "/.config").c_str(), 0755);
    const std::string d = home + "/.config/optic-bench";
    mkdir(d.c_str(), 0700);
    return d;
}

bool write_private(const std::string& p, const std::string& text) {
    const int fd = ::open(p.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return false;
    const bool ok = ::write(fd, text.data(), text.size()) == static_cast<ssize_t>(text.size());
    ::close(fd);
    return ok;
}

struct Job {
    BoardAnswer::Kind kind;
    std::string method, path, json;
};

class CurlBoard final : public Board {
public:
    CurlBoard() {
        dir_ = config_dir();
        server_ = read_text(dir_ + "/server");
        if (const char* e = std::getenv("OPTIC_BENCH_SERVER"); e && *e) server_ = e;
        if (server_.empty()) server_ = read_text("/etc/optic-bench-server.conf");
        while (!server_.empty() && server_.back() == '/') server_.pop_back();
        worker_ = std::thread([this] { run(); });
    }
    ~CurlBoard() override {
        {
            std::lock_guard<std::mutex> l(m_);
            quit_ = true;
        }
        cv_.notify_all();
        if (worker_.joinable()) worker_.join();
    }
    std::string server() override { std::lock_guard<std::mutex> l(m_); return server_; }
    void submit(const std::string& json) override { push({BoardAnswer::Submit, "POST", "/api/bench/results", json}); }
    void top(const std::string& by, int limit) override {
        push({BoardAnswer::Top, "GET", "/api/bench/board?by=" + by + "&limit=" + std::to_string(limit), {}});
    }
    bool take(BoardAnswer& out) override {
        std::lock_guard<std::mutex> l(m_);
        if (done_.empty()) return false;
        out = std::move(done_.front());
        done_.pop_front();
        return true;
    }
    bool busy() override { std::lock_guard<std::mutex> l(m_); return running_ || !jobs_.empty(); }

private:
    void push(const Job& j) {
        {
            std::lock_guard<std::mutex> l(m_);
            jobs_.push_back(j);
        }
        cv_.notify_one();
    }

    static int ask(std::vector<std::string> argv, std::string& body) {
        const std::string out = run_capture(argv, 40);
        const size_t nl = out.rfind('\n');
        body = nl == std::string::npos ? "" : out.substr(0, nl);
        return nl == std::string::npos ? 0 : std::atoi(out.c_str() + nl + 1);
    }

    void run() {
        for (;;) {
            Job j;
            std::string base;
            {
                std::unique_lock<std::mutex> l(m_);
                running_ = false;
                cv_.wait(l, [this] { return quit_ || !jobs_.empty(); });
                if (quit_) return;
                j = jobs_.front();
                jobs_.pop_front();
                running_ = true;
                base = server_;
            }
            BoardAnswer a;
            a.kind = j.kind;
            if (!base.empty()) {
                // argv only, never a shell; the JSON is one argument
                std::vector<std::string> argv = {"curl", "-s", "--connect-timeout", "8", "-m", "30", "-X", j.method, "-w", "\n%{http_code}"};
                if (!j.json.empty()) argv.insert(argv.end(), {"-H", "Content-Type: application/json", "--data-binary", j.json});
                argv.push_back(base + j.path);
                a.http = ask(argv, a.body);
                // The server has moved? (no answer, or a tunnel's "nobody home" page.) Ask the
                // pointer where it lives now, and if that place answers as the board, go there.
                if (a.http == 0 || a.http == 502 || a.http == 530) {
                    const std::string moved = find_server(base);
                    if (!moved.empty()) {
                        argv.back() = moved + j.path;
                        a.http = ask(argv, a.body);
                    }
                }
            }
            std::lock_guard<std::mutex> l(m_);
            done_.push_back(std::move(a));
        }
    }

    // Where the board lives now, per the pointer: a tiny text file at an address that never
    // changes, whose first line is the server's address. "" = no pointer, same place, or not an
    // Optic Bench board. Only https addresses are accepted. Asked at most once a minute.
    std::string find_server(const std::string& current) {
        std::string pointer = read_text("/etc/optic-bench-pointer.conf");
        bool test = false;
        if (const char* e = std::getenv("OPTIC_BENCH_POINTER"); e && *e) { pointer = e; test = true; }
        if (pointer.empty()) return "";
        const time_t now = time(nullptr);
        if (now - pointer_asked_ < 60) return "";
        pointer_asked_ = now;
        if (!test && pointer.rfind("https://", 0) != 0) return "";
        std::string got = run_capture({"curl", "-s", "-L", "--connect-timeout", "8", "-m", "15", "--max-filesize", "2000", pointer}, 20);
        got = got.substr(0, got.find_first_of("\r\n"));
        while (!got.empty() && (got.back() == '/' || got.back() == ' ')) got.pop_back();
        if (got.size() < 12 || got.size() > 200 || got == current) return "";
        if (got.rfind("https://", 0) != 0 && !(test && got.rfind("http://", 0) == 0)) return "";
        for (const char c : got)
            if (!(std::isalnum(static_cast<unsigned char>(c)) || std::strchr(":/.-_", c))) return "";
        const std::string probe = run_capture({"curl", "-s", "--connect-timeout", "8", "-m", "15", "-w", "\n%{http_code}",
                                               got + "/api/bench/board?limit=1"}, 20);
        if (probe.size() < 5 || probe.substr(probe.size() - 4) != "\n200" || probe.find("\"board\":\"optic-bench\"") == std::string::npos) return "";
        write_private(dir_ + "/server", got + "\n");
        std::lock_guard<std::mutex> l(m_);
        server_ = got;
        return got;
    }

    time_t pointer_asked_{0};
    std::string dir_, server_;
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<Job> jobs_;
    std::deque<BoardAnswer> done_;
    bool quit_{false}, running_{false};
    std::thread worker_;
};

}  // namespace

std::unique_ptr<Board> make_board() { return std::make_unique<CurlBoard>(); }

bool nick_ok(const std::string& n) {
    if (n.empty()) return true;
    if (n.size() < 3 || n.size() > 20) return false;
    for (const char c : n)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return false;
    return true;
}
std::string load_nick() {
    const std::string n = read_text(config_dir() + "/nick");
    return nick_ok(n) ? n : "";
}
void save_nick(const std::string& nick) { write_private(config_dir() + "/nick", nick + "\n"); }

}  // namespace bench
