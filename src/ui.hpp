#pragma once
#include "mesh.hpp"
#include <SDL3/SDL.h>
#include <functional>
namespace mk {
constexpr uint32_t ivory = rgb(0xf6f1dc), accent = rgb(0xffc364), mint = rgb(0x74e3cf), dim = rgb(0x98b5bd),
                   ink = rgb(0x0b1a25), plate = rgb(0x081721, 213);
struct Canvas {
    Mesh vertices;
    float w, h, s, ox, oy;
    Canvas(int width, int height);
    void rect(float x, float y, float width, float height, uint32_t color, float texture = -1);
    void text(float x, float y, std::string str, float pixels, uint32_t color = ivory, bool center = false);
    void ring(float x, float y, float r, uint32_t color);
};
struct Row {
    std::string key, value;
    std::function<void(int)> change;
};
enum Action { None, Start, Resume, Leave, Exit };
struct Menu {
    Rules &r;
    bool paused = false;
    int page = 0, selected = 0;
    std::map<std::string, std::string> dict;
    std::string locale, editing, entry, notice;
    void save();
    void recall();
    Menu(Rules &rules) : r(rules) {}
    std::string tr(std::string s);
    void refresh();
    std::vector<Row> rows();
    Action event(const SDL_Event &, Canvas &, SDL_Window *);
    void draw(Canvas &, bool loading = false);
    Push globe(Canvas &);
};
void statusbar(Canvas &, Menu &, const Clock &, std::string biome, int height, int slot, int hp, int count,
               bool flying);
} // namespace mk
