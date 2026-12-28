#include "ui.hpp"
#include <algorithm>
#include <cmath>
#include <format>
#include <fstream>
#include <iomanip>
#include <numbers>
#include <random>
namespace mk {
namespace {
constexpr uint8_t font[][7] = {
    {14, 17, 17, 31, 17, 17, 17}, {30, 17, 17, 30, 17, 17, 30}, {15, 16, 16, 16, 16, 16, 15},
    {30, 17, 17, 17, 17, 17, 30}, {31, 16, 16, 30, 16, 16, 31}, {31, 16, 16, 30, 16, 16, 16},
    {15, 16, 16, 23, 17, 17, 14}, {17, 17, 17, 31, 17, 17, 17}, {31, 4, 4, 4, 4, 4, 31},
    {7, 2, 2, 2, 2, 18, 12},      {17, 18, 20, 24, 20, 18, 17}, {16, 16, 16, 16, 16, 16, 31},
    {17, 27, 21, 21, 17, 17, 17}, {17, 25, 25, 21, 19, 19, 17}, {14, 17, 17, 17, 17, 17, 14},
    {30, 17, 17, 30, 16, 16, 16}, {14, 17, 17, 17, 21, 18, 13}, {30, 17, 17, 30, 20, 18, 17},
    {15, 16, 16, 14, 1, 1, 30},   {31, 4, 4, 4, 4, 4, 4},       {17, 17, 17, 17, 17, 17, 14},
    {17, 17, 17, 17, 17, 10, 4},  {17, 17, 17, 21, 21, 21, 10}, {17, 17, 10, 4, 10, 17, 17},
    {17, 17, 10, 4, 4, 4, 4},     {31, 1, 2, 4, 8, 16, 31},     {14, 17, 19, 21, 25, 17, 14},
    {4, 12, 4, 4, 4, 4, 14},      {14, 17, 1, 2, 4, 8, 31},     {30, 1, 1, 14, 1, 1, 30},
    {2, 6, 10, 18, 31, 2, 2},     {31, 16, 16, 30, 1, 1, 30},   {14, 16, 16, 30, 17, 17, 14},
    {31, 1, 2, 4, 8, 8, 8},       {14, 17, 17, 14, 17, 17, 14}, {14, 17, 17, 15, 1, 1, 14},
    {0, 0, 0, 0, 0, 6, 6},        {0, 6, 6, 0, 6, 6, 0},        {0, 0, 0, 31, 0, 0, 0},
    {0, 4, 4, 31, 4, 4, 0},       {1, 1, 2, 4, 8, 16, 16},      {2, 4, 8, 16, 8, 4, 2},
    {8, 4, 2, 1, 2, 4, 8},        {0, 0, 0, 0, 0, 0, 31},       {4, 4, 4, 4, 4, 0, 4},
    {10, 31, 10, 10, 10, 31, 10}, {14, 17, 1, 2, 4, 0, 4},      {0, 0, 0, 0, 0, 4, 8},
    {0, 0, 31, 0, 31, 0, 0},      {17, 2, 4, 8, 17, 0, 0}};
constexpr std::string_view glyphs = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.:-+/<>_!#?,=%";
constexpr const char *tabs[] = {"WORLD", "VIDEO", "PLAY", "ONLINE", "MORE"};
} // namespace
Canvas::Canvas(int width, int height)
    : w(width), h(height), s(std::min(w / 1280, h / 720)), ox((w - 1280 * s) * .5), oy((h - 720 * s) * .5) {
    vertices.reserve(18000);
}
void Canvas::rect(float x, float y, float width, float height, uint32_t c, float tile) {
    float l = (ox + x * s) * 2 / w - 1, t = (oy + y * s) * 2 / h - 1;
    float r = l + width * s * 2 / w, b = t + height * s * 2 / h;
    vertices.insert(vertices.end(), {{l, t, tile, c, 0},
                                     {r, t, tile, c, 255},
                                     {r, b, tile, c, 65535},
                                     {l, t, tile, c, 0},
                                     {r, b, tile, c, 65535},
                                     {l, b, tile, c, 65280}});
}
void Canvas::text(float x, float y, std::string str, float scale, uint32_t c, bool center) {
    if (center)
        x -= (str.size() * 6 - 1) * scale * .5f;
    for (unsigned char letter : str) {
        auto k = glyphs.find(char(std::toupper(letter)));
        if (k < std::size(font))
            for (int j = 0; j < 7; j++) {
                int run = 0;
                for (int a = 0; a <= 5; a++) {
                    if (a < 5 && ((font[k][j] >> (4 - a)) & 1)) {
                        ++run;
                        continue;
                    }
                    if (run)
                        rect(x + scale * (a - run), y + scale * j, run * scale, scale, c);
                    run = 0;
                }
            }
        x += scale * 6;
    }
}
void Canvas::ring(float x, float y, float r, uint32_t c) {
    for (int i = 0; i < 240; i++) {
        float a = i * std::numbers::pi_v<float> / 120;
        rect(x + r * cos(a), y + r * sin(a), 2, 2, c);
    }
}
std::string Menu::tr(std::string s) {
    auto it = dict.find(s);
    return it == dict.end() ? s : it->second;
}
void Menu::save() {
    std::filesystem::create_directories("local");
    std::ofstream out("local/last.tmp");
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out << std::setprecision(17);
#define STORE(field) out << #field << "=" << r.field << '\n'
    STORE(mode);
    STORE(style);
    STORE(seed);
    STORE(latitude);
    STORE(longitude);
    STORE(radius);
    STORE(limit);
    STORE(flatHeight);
    STORE(distance);
    STORE(quality);
    STORE(fov);
    STORE(clouds);
    STORE(tileSize);
    STORE(pack);
    STORE(vsync);
    STORE(sensitivity);
    STORE(uploads);
    STORE(trees);
    STORE(ores);
    STORE(caves);
    STORE(relief);
    STORE(scale);
    STORE(peaceful);
    STORE(showHud);
    STORE(dayMinutes);
    STORE(seasonDays);
    STORE(name);
    STORE(skin);
    STORE(port);
    STORE(voice);
    STORE(language);
    STORE(mobs);
    STORE(cycle);
    STORE(reach);
    STORE(breakTime);
    STORE(placeDelay);
#undef STORE
    out.close();
    std::filesystem::rename("local/last.tmp", "local/last.conf");
    notice = "PRESET SAVED";
}
void Menu::recall() {
    if (!std::filesystem::exists("local/last.conf")) {
        notice = "NO PRESET";
        return;
    }
    Rules copy = r;
    copy.read("local/last.conf");
    copy.validate();
    r = std::move(copy);
    notice = "PRESET LOADED";
    selected = page = 0;
    refresh();
}
void Menu::refresh() {
    if (locale != r.language) {
        dict = values("lang/" + r.language + ".ini");
        locale = r.language;
    }
}
std::vector<Row> Menu::rows() {
    std::vector<Row> list;
    auto add = [&](std::string k, std::string v, std::function<void(int)> f) { list.push_back({k, v, f}); };
    auto range = [&](std::string k, int &value, int lo, int hi, int step, std::string ext = "") {
        add(k, std::to_string(value) + ext, [&value, lo, hi, step](int a) {
            value = std::clamp(int64_t(value) + int64_t(a) * step, int64_t(lo), int64_t(hi));
        });
    };
    auto distance = [&] {
        add("DISTANCE", std::to_string(r.distance), [this](int sign) {
            const int step = (r.distance > 256 || (r.distance == 256 && sign > 0)) ? 32 : 4;
            r.distance = std::clamp(r.distance + sign * step, 4, MaxDistance);
        });
    };
    auto toggle = [&](std::string k, bool &value) {
        add(k, tr(value ? "ON" : "OFF"), [&value](int) { value = !value; });
    };
    auto slider = [&](std::string k, double &value, double lo, double hi, double by) {
        add(k, std::format("{:.2f}", value),
            [&value, lo, hi, by](int d) { value = std::clamp(value + d * by, lo, hi); });
    };
    if (page == 0 && !paused) {
        add("MAP", tr(modes[r.mode]), [this](int a) { r.mode = (r.mode + a + 4) % 4; });
        add("MODE", tr(styles[r.style]), [this](int a) { r.style = (r.style + a + 3) % 3; });
        range("SEED", r.seed, INT_MIN, INT_MAX, 1);
        if (r.round()) {
            slider("LATITUDE", r.latitude, -90, 90, 1);
            slider("LONGITUDE", r.longitude, -180, 180, 1);
            range("RADIUS", r.radius, 10000, 100000000, 100000, " M");
        } else if (r.mode == Flat)
            range("GROUND", r.flatHeight, Bottom + 1, Top - 10, 1, " M");
        else
            slider("SCALE", r.scale, .1, 20, .1);
        range("BORDER", r.limit, 0, 1000000000, 1024, " M");
    } else if (page == 0) {
        distance();
        range("FOV", r.fov, 40, 105, 5);
        toggle("CLOUDS", r.clouds);
        toggle("HUD", r.showHud);
        slider("SENSITIVITY", r.sensitivity, .01, 2, .01);
        add("LANGUAGE", r.language, [this](int) { r.language = r.language == "en" ? "pl" : "en"; });
    } else if (page == 1) {
        distance();
        add("QUALITY", tr(std::array{"LOW", "MEDIUM", "HIGH", "ULTRA", "EXTREME", "MAX"}[r.quality]),
            [this](int a) { r.quality = (r.quality + a + MaxQuality + 1) % (MaxQuality + 1); });
        range("FOV", r.fov, 40, 105, 5);
        toggle("CLOUDS", r.clouds);
        if (!paused) {
            add("TEXTURES", std::to_string(r.tileSize) + " PX",
                [this](int a) { r.tileSize = std::clamp(a < 0 ? r.tileSize / 2 : r.tileSize * 2, 8, 512); });
            add("PACK", r.pack == "textures" ? "CLASSIC" : "DEFAULT",
                [this](int) { r.pack = r.pack == "textures" ? "packs/default" : "textures"; });
            toggle("VSYNC", r.vsync);
        } else
            range("UPLOADS", r.uploads, 1, 128, 1);
    } else if (page == 2) {
        if (!paused) {
            slider("RELIEF", r.relief, .05, 8, .1);
            slider("TREES", r.trees, 0, 5, .25);
            slider("ORES", r.ores, 0, 5, .25);
            toggle("CAVES", r.caves);
        }
        toggle("PEACEFUL", r.peaceful);
        range("DAY LENGTH", r.dayMinutes, 1, 1440, 4, " MIN");
        range("SEASON", r.seasonDays, 1, 365, 1, " D");
    } else if (page == 3) {
        if (!paused) {
            add("SERVER", r.host.empty() ? tr("LOCAL") : r.host,
                [this](int) { r.host = r.host.empty() ? "127.0.0.1" : ""; });
            range("PORT", r.port, 1, 65535, 1);
            add("NAME", r.name, [](int) {});
            add("SKIN", r.skin == "skins/amber.ini" ? "AMBER" : "LAGOON", [this](int) {
                r.skin = r.skin == "skins/amber.ini" ? "skins/lagoon.ini" : "skins/amber.ini";
            });
        }
        add("VOICE", tr(std::array{"OFF", "NEARBY", "GLOBAL"}[r.voice]),
            [this](int a) { r.voice = (r.voice + a + 3) % 3; });
        add("LANGUAGE", r.language, [this](int) { r.language = r.language == "en" ? "pl" : "en"; });
    } else {
        toggle("MOBS", r.mobs);
        toggle("CYCLE", r.cycle);
        slider("REACH", r.reach, 1., 20., .5);
        slider("BREAK TIME", r.breakTime, .01, 60., .05);
        slider("PLACE DELAY", r.placeDelay, .04, 10., .02);
        slider("SENSITIVITY", r.sensitivity, .01, 2., .01);
        if (!paused)
            slider("SCALE", r.scale, .1, 20, .1);
    }
    return list;
}
Action Menu::event(const SDL_Event &e, Canvas &c, SDL_Window *w) {
    auto list = rows();
    int n = int(list.size());
    selected = std::clamp(selected, 0, n);
    int key = e.type == SDL_EVENT_KEY_DOWN ? e.key.scancode : 0;
    if (!editing.empty()) {
        if (e.type == SDL_EVENT_TEXT_INPUT) {
            for (char ch : std::string_view(e.text.text))
                if (entry.size() < 20 && ch > 32 && ch < 127)
                    entry += ch;
        }
        if (key == SDL_SCANCODE_BACKSPACE && !entry.empty())
            entry.pop_back();
        if (key == SDL_SCANCODE_ESCAPE || key == SDL_SCANCODE_RETURN) {
            if (key == SDL_SCANCODE_RETURN) {
                auto old = r;
                try {
                    if (editing == "SEED")
                        r.seed = std::stoi(entry);
                    if (editing == "SERVER")
                        r.host = entry;
                    if (editing == "NAME" && !entry.empty())
                        r.name = entry;
                    if (editing == "PORT")
                        r.port = std::stoi(entry);
                    if (editing == "RADIUS")
                        r.radius = std::stoi(entry);
                    if (editing == "BORDER")
                        r.limit = std::stoi(entry);
                    if (editing == "LATITUDE")
                        r.latitude = std::stod(entry);
                    if (editing == "LONGITUDE")
                        r.longitude = std::stod(entry);
                    r.validate();
                } catch (...) {
                    r = old;
                }
            }
            editing.clear();
            entry.clear();
            SDL_StopTextInput(w);
        }
        return None;
    }
    if (key || e.type == SDL_EVENT_MOUSE_BUTTON_DOWN)
        notice.clear();
    if (key == SDL_SCANCODE_ESCAPE)
        return paused ? Resume : Exit;
    if (key == SDL_SCANCODE_TAB) {
        page = (page + 1) % 5;
        selected = 0;
        return None;
    }
    if (key == SDL_SCANCODE_Q && paused)
        return Leave;
    if (key == SDL_SCANCODE_R && !paused)
        r.seed = std::random_device{}() & 0x7fffffff;
    if (key == SDL_SCANCODE_UP)
        selected = (selected + n) % (n + 1);
    if (key == SDL_SCANCODE_DOWN)
        selected = (selected + 1) % (n + 1);
    int direction = (key == SDL_SCANCODE_RIGHT) - (key == SDL_SCANCODE_LEFT);
    bool edit = key == SDL_SCANCODE_E, go = key == SDL_SCANCODE_RETURN;
    if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT) {
        int w0, h0;
        SDL_GetWindowSize(w, &w0, &h0);
        float x = (e.button.x * c.w / w0 - c.ox) / c.s, y = (e.button.y * c.h / h0 - c.oy) / c.s;
        if (!paused && r.round()) {
            double east = (x - 924) / 217, north = (337 - y) / 217, d = east * east + north * north;
            if (d <= 1) {
                Frame f(r.latitude, r.longitude);
                auto ll = Frame::location(f.center * std::sqrt(1 - d) + f.east * east - f.south * north);
                r.latitude = ll.x;
                r.longitude = ll.y;
                return None;
            }
        }
        if (x >= 80 && x < 560) {
            if (y >= 168 && y < 219) {
                page = int(x - 80) / 96;
                selected = 0;
                return None;
            }
            if (y >= 232 && y < 232 + n * 44) {
                selected = int(y - 232) / 44;
                direction = x < 360 ? -1 : 1;
                edit = x > 307 && x < 520;
            }
            if (y >= 565 && y <= 625)
                go = true;
            if (y >= 638 && y < 685)
                return paused ? Leave : Exit;
        }
    }
    if (go)
        return paused ? Resume : Start;
    if (selected < n) {
        auto &row = list[selected];
        if (edit && !paused &&
            (row.key == "SEED" || row.key == "NAME" || row.key == "SERVER" || row.key == "PORT" ||
             row.key == "LATITUDE" || row.key == "LONGITUDE" || row.key == "RADIUS" || row.key == "BORDER")) {
            editing = row.key;
            entry = "";
            SDL_StartTextInput(w);
            return None;
        }
        if (direction)
            row.change(direction);
    }
    return None;
}
Push Menu::globe(Canvas &c) {
    Frame f(r.round() ? r.latitude : 32, r.round() ? r.longitude : 41);
    V n = f.center, u = -f.south, v = f.east;
    if (!r.round())
        v = -v;
    // Looking inward along the surface normal with geographic north up.
    glm::mat4 rows(1);
    float cx = (c.ox + c.s * 924) * 2 / c.w - 1, cy = (c.oy + c.s * 337) * 2 / c.h - 1, rad = c.s * 434 / c.h;
    rows[0] = glm::vec4(v * (rad * c.h / c.w), cx);
    rows[1] = glm::vec4(-u * rad, cy);
    rows[2] = glm::vec4(n * .4f, .5f);
    Push pc{};
    pc.vp = glm::transpose(rows);
    pc.extra = glm::vec4(n, r.round() ? 0 : -1);
    pc.offset = {cx, cy, r.round() ? rad : -1, 0};
    pc.sun = glm::vec4(glm::normalize(n * .72f + u * .44f - v * .62f), 1);
    pc.params = {0, c.w / c.h, -1, 0};
    return pc;
}
void Menu::draw(Canvas &c, bool loading) {
    refresh();
    auto list = rows();
    c.text(80, 57, "MINKRAFT", 9, rgb(0x226568));
    c.text(80, 51, "MINKRAFT", 9, ivory);
    c.text(82, 134, paused ? tr("PAUSED") : "PLANETARY EDITION   /   " MK_VERSION, 2, mint);
    for (int i = 0; i < 5; i++) {
        c.rect(80 + i * 96, 172, 94, 41, page == i ? mint : rgb(0x193342));
        c.text(127 + i * 96, 186, tr(tabs[i]), 2, page == i ? ink : dim, true);
    }
    for (int i = 0; i < int(list.size()); i++) {
        auto &item = list[i];
        int y = 232 + i * 44;
        bool active = selected == i;
        c.rect(80, y, 478, 41, active ? rgb(0x274958) : rgb(0x102632, 230));
        if (active)
            c.rect(80, y, 4, 41, accent);
        c.text(98, y + 14, tr(item.key), 2, active ? ivory : dim);
        std::string label = editing == item.key ? entry + "_" : item.value;
        c.text(267, y + 14, "<", 2, dim);
        c.text(532, y + 14, ">", 2, dim);
        c.text(405, y + 14, label, label.size() > 17 ? 1.5 : 2, active ? accent : ivory, true);
    }
    c.rect(80, 571, 478, 56, rgb(0xb87534));
    c.rect(80, 565, 478, 56, accent);
    c.text(319, 583,
           loading          ? tr("LOADING")
           : paused         ? tr("RESUME")
           : r.host.empty() ? tr("ENTER WORLD")
                            : tr("JOIN SERVER"),
           3, ink, true);
    c.text(82, 651, paused ? tr("Q SAVE AND LEAVE") : tr("ESC QUIT"), 2, dim);
    if (paused) {
        c.text(700, 173, tr("CONTROLS"), 4, mint);
        int y = 239;
        for (auto line :
             {"WASD   MOVE     SPACE   JUMP", "SHIFT  SNEAK    CTRL    RUN", "LMB    MINE     RMB     BUILD",
              "F      FLIGHT   V       TALK", "1-9    BLOCK    WHEEL   MORE", "F2     PHOTO    F3      STATS",
              "F11    FULLSCREEN"}) {
            c.text(700, y, tr(line), 2, ivory);
            y += 43;
        }
    } else {
        if (r.round())
            c.ring(924, 337, 235, rgb(0x6ab6be, 130));
        for (int dx : {-1, 1}) {
            c.rect(924 + dx * 15 - 6, 336, 12, 2, accent);
            c.rect(923, 337 + dx * 15 - 6, 2, 12, accent);
        }
        c.rect(921, 334, 6, 6, accent);
        c.text(924, 66, r.round() ? "N" : tr(modes[r.mode]), 2, mint, true);
        c.text(924, 596,
               r.round() ? std::format("{:.4f}   /   {:.4f}", r.latitude, r.longitude)
                         : std::format("SEED   {}", r.seed),
               2, ivory, true);
        c.text(924, 629, tr("R RANDOM SEED  /  E EDIT"), 2, mint, true);
    }
    c.text(82, 683, tr(notice.empty() ? (paused ? "F5 SAVE PRESET" : "F5 SAVE PRESET    F6 LOAD") : notice),
           1.6, mint);
    c.text(924, 670, tr("TAB PAGE    ARROWS CHANGE    ENTER PLAY"), 2, dim, true);
}
void statusbar(Canvas &c, Menu &m, const Clock &clock, std::string biome, int y, int slot, int hp, int count,
               bool flying) {
    auto &r = m.r;
    c.rect(23, 22, 280, 62, plate);
    c.rect(23, 22, 4, 62, mint);
    c.text(40, 34, biome, biome.size() > 21 ? 1.65 : 2, ivory);
    c.text(40, 60, std::format("{} M   /   {}", y, m.tr(flying ? "FLIGHT" : styles[r.style])), 1.55, mint);
    c.rect(1015, 22, 242, 42, plate);
    auto season = m.tr(std::array{"SPRING", "SUMMER", "AUTUMN", "WINTER"}[clock.season]);
    c.text(1136, 36, std::format("{}   {:02}:{:02}", season, clock.hour, clock.minute), 2, ivory, true);
    c.rect(629, 358, 22, 4, plate);
    c.rect(638, 349, 4, 22, plate);
    c.rect(630, 359, 20, 2, ivory);
    c.rect(639, 350, 2, 20, ivory);
    int start = std::min((slot / 9) * 9, int(r.palette.size()) - 9);
    c.rect(383, 636, 514, 64, plate);
    for (int i = 0; i < 9; i++) {
        auto &item = r.mat[r.palette[start + i]];
        int x = 389 + i * 56;
        bool sel = start + i == slot;
        c.rect(x, 642, 52, 52, sel ? accent : rgb(0x38505b, 230));
        c.rect(x + 3, 645, 46, 46, ink);
        c.rect(x + 8, 650, 36, 36, item.color, item.tile);
        if (r.palette[start + i] == Torch) {
            c.rect(x + 8, 650, 36, 36, ink);
            c.rect(x + 23, 658, 7, 25, ~0u, 6);
            c.rect(x + 20, 651, 13, 12, accent);
        }
        c.rect(x + 3, 645, 13, 14, plate);
        c.text(x + 6, 647, std::to_string(i + 1), 1.25, sel ? accent : ivory);
    }
    std::string label = m.tr(r.mat[r.palette[slot]].name);
    if (r.style == Survival)
        label += "  X" + std::to_string(count);
    int width = int(label.size()) * 12 + 30;
    c.rect(640 - width / 2, 597, width, 30, plate);
    c.text(640, 605, label, 2, ivory, true);
    if (r.style == Survival)
        for (int i = 0; i < 10; i++)
            c.rect(26 + 20 * i, 662, 16, 15, hp > 2 * i ? rgb(0xf97057) : plate);
}
} // namespace mk
