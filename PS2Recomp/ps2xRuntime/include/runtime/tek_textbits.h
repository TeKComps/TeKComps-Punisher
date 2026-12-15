#pragma once
// v1.0.11 item 26: a line of text as 1-bit pixels (Windows GDI, Arial bold, no smoothing), for painting into the game's
// own 4-bit pictures. bits: w*h bytes, 1 = ink. Empty / false when it can't be drawn.
#include <cstdint>
#include <string>
#include <vector>

namespace tek_textbits
{
    bool draw(const std::string &text, int pixelHeight, std::vector<uint8_t> &bits, int &w, int &h);
}
