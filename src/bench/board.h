// The results board: posts a result and reads the top list, with curl, on a worker thread.
// Nothing here blocks the screen, and without a network the rest of the app is unaffected.
#pragma once

#include <memory>
#include <string>

namespace bench {

struct BoardAnswer {
    enum Kind { Submit, Top } kind{Submit};
    int http{0};          // 0: could not reach the server
    std::string body;     // JSON text
};

class Board {
public:
    virtual ~Board() = default;
    virtual std::string server() = 0;                       // "" = none set
    virtual void submit(const std::string& json) = 0;       // POST /api/bench/results
    virtual void top(const std::string& by, int limit) = 0; // GET /api/bench/board
    virtual bool take(BoardAnswer& out) = 0;                // the next finished request, if any
    virtual bool busy() = 0;
};
std::unique_ptr<Board> make_board();

// the optional nickname shown on the board (kept in ~/.config/optic-bench/nick)
std::string load_nick();
void save_nick(const std::string& nick);
bool nick_ok(const std::string& nick);      // "" or 3-20 of a-z 0-9 _

}  // namespace bench
