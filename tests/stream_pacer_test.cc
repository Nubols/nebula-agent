#include "tui/stream_pacer.hpp"
#include <cstdlib>
#include <iostream>
void require(bool value) {
    if (!value)
        std::exit(1);
}
int main() {
    tui::StreamPacer near, far;
    require(far.advance(1000, .01) > near.advance(10, .01));
    tui::StreamPacer timer;
    require(timer.advance(1, .001) == 0);
    require(timer.advance(1, .02) == 1);
    require(timer.advance(0, 10) == 0);
    require(timer.advance(1, .001) == 0);
    require(tui::character_count("aπ界😀") == 4);
    require(tui::character_prefix("aπ界😀", 0, 2) == 3);
    require(tui::character_prefix("aπ界😀", 3, 2) == 10);
    tui::StreamPacer drain;
    size_t remaining = 10000;
    for (int i = 0; i < 500 && remaining; ++i)
        remaining -= drain.advance(remaining, .008);
    require(remaining == 0);
    std::cout << "PASS: adaptive Unicode streaming pace and bounded catch-up\n";
}
