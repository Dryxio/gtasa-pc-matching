// The interface drawn over the game (ui.h), in one look: dark panels the game shows through, thin white text, and
// colour only for the players' names. Sizes are those of a 900-pixel-high screen, scaled to the screen's height.
#include "ui.h"
#include "script.h"
#include "ui_draw.h"

#include "mp_client.h"

#include "text.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

namespace {

struct Colour {
    unsigned char red, green, blue;
};

const Colour kWhite = {255, 255, 255};
const Colour kPanel = {14, 16, 22};
const float kPanelAlpha = 0.70f;
// a player's colour is its id's, among these
const Colour kNames[] = {{255, 111, 159}, {77, 163, 255}, {245, 166, 35}, {59, 178, 115},
                         {179, 136, 255}, {255, 138, 101}, {77, 208, 225}, {220, 231, 117}};

const size_t kMaxLines = 60;        // of chat kept
const int kMaxCharacters = 120;     // of a line typed: the server's limit (proto.rs, MAX_CHAT_CHARS)
const double kChatShown = 10.0;     // seconds the chat stays after its last line
const double kKillShown = 8.0;      // seconds a kill stays in the feed
const double kFade = 1.0;           // the last second of each fades
const float kTagFar = 40.0f;        // metres from which a name isn't shown
const float kTagFades = 10.0f;      // and the metres before that over which it fades

struct Line {
    std::string name;  // empty for a line of the server's own
    Colour colour;
    std::string text;
    double when;
};

struct Kill {
    std::string killer, weapon, victim;
    Colour killerColour, victimColour;
    double when;
};

struct Tag {
    std::string name;
    Colour colour;
    float x, y, distance;
};

bool started;
bool french;
std::deque<Line> lines;
std::deque<Kill> kills;
std::vector<Tag> tags;
bool typing;
bool skipOpeningKey;  // the key that opened the chat also writes its letter: left out
std::string typed;
std::deque<std::string> sent;
struct Score {
    unsigned id;
    std::string name;
    int kills, deaths, ping;
};
std::vector<Score> scores;
int scoresTotal;
unsigned scoresOwn;
bool scoresShown;
std::vector<MpUiQuad> quads;
float fade = 1.0f;  // what is being drawn is this solid

double Now()
{
    static const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

Colour ColourOf(unsigned id)
{
    return kNames[id % (sizeof(kNames) / sizeof(kNames[0]))];
}

int Characters(const std::string &text)
{
    int count = 0;
    for (size_t at = 0; at < text.size(); at += MpTextCharBytes(text.c_str() + at))
        count++;
    return count;
}

// 1 when shown, down to 0 over the last second of `shown` seconds
float Fading(double age, double shown)
{
    if (age >= shown)
        return 0.0f;
    return age > shown - kFade ? (float)((shown - age) / kFade) : 1.0f;
}

void Plain(float x0, float y0, float x1, float y1, Colour colour, float alpha)
{
    MpUiQuad quad = {x0, y0, x1, y1, 0.0f, 0.0f, 0.0f, 0.0f, -1, colour.red, colour.green, colour.blue,
                     (unsigned char)(255.0f * alpha * fade)};
    quads.push_back(quad);
}

// A rectangle with round corners: a cross of plain rectangles and a quarter of a disc in each corner.
void Rounded(float x0, float y0, float x1, float y1, int radius, Colour colour, float alpha)
{
    MpTextQuad disc;
    if (radius * 2 > x1 - x0)
        radius = (int)((x1 - x0) / 2);
    if (radius * 2 > y1 - y0)
        radius = (int)((y1 - y0) / 2);
    if (radius < 1 || !MpTextDisc(radius, &disc)) {
        Plain(x0, y0, x1, y1, colour, alpha);
        return;
    }
    float r = (float)radius;
    Plain(x0 + r, y0, x1 - r, y1, colour, alpha);
    Plain(x0, y0 + r, x0 + r, y1 - r, colour, alpha);
    Plain(x1 - r, y0 + r, x1, y1 - r, colour, alpha);
    float um = (disc.u0 + disc.u1) * 0.5f, vm = (disc.v0 + disc.v1) * 0.5f;
    unsigned char solid = (unsigned char)(255.0f * alpha * fade);
    MpUiQuad corners[4] = {
        {x0, y0, x0 + r, y0 + r, disc.u0, disc.v0, um, vm, disc.page, colour.red, colour.green, colour.blue, solid},
        {x1 - r, y0, x1, y0 + r, um, disc.v0, disc.u1, vm, disc.page, colour.red, colour.green, colour.blue, solid},
        {x0, y1 - r, x0 + r, y1, disc.u0, vm, um, disc.v1, disc.page, colour.red, colour.green, colour.blue, solid},
        {x1 - r, y1 - r, x1, y1, um, vm, disc.u1, disc.v1, disc.page, colour.red, colour.green, colour.blue, solid},
    };
    quads.insert(quads.end(), corners, corners + 4);
}

float Width(int font, int pixels, const std::string &text)
{
    return MpTextLine(font, pixels, text.c_str(), 0.0f, 0.0f, 0.0f, NULL);
}

// Writes the text there, no wider than `limit` (0 for no limit), and returns its width. Letters take the colour;
// emoji keep theirs.
float Write(int font, int pixels, const std::string &text, float x, float y, float limit, Colour colour, float alpha)
{
    static std::vector<MpTextQuad> shapes;
    shapes.clear();
    float width = MpTextLine(font, pixels, text.c_str(), x, y, limit, &shapes);
    for (size_t i = 0; i < shapes.size(); i++) {
        const MpTextQuad &shape = shapes[i];
        Colour tint = shape.colour ? kWhite : colour;
        MpUiQuad quad = {shape.x0, shape.y0, shape.x1, shape.y1, shape.u0, shape.v0, shape.u1, shape.v1, shape.page,
                         tint.red, tint.green, tint.blue,
                         (unsigned char)(255.0f * (shape.colour ? 1.0f : alpha) * fade)};
        quads.push_back(quad);
    }
    return width;
}

// The text cut into rows no wider than `width`, the first one `first` wide: at spaces, or inside a word too long
// for a row.
void Wrap(int pixels, const std::string &text, float first, float width, std::vector<std::string> *rows)
{
    std::string row;
    float room = first;
    size_t at = 0;
    while (at <= text.size()) {
        size_t end = text.find(' ', at);
        if (end == std::string::npos)
            end = text.size();
        std::string word = text.substr(at, end - at);
        at = end + 1;
        std::string longer = row.empty() ? word : row + " " + word;
        if (Width(MP_TEXT_REGULAR, pixels, longer) <= room) {
            row = longer;
            continue;
        }
        if (!row.empty()) {
            rows->push_back(row);
            room = width;
        }
        // a word wider than a row is cut where it stops fitting
        while (Width(MP_TEXT_REGULAR, pixels, word) > room) {
            size_t fits = 0;
            while (fits < word.size()) {
                size_t next = fits + MpTextCharBytes(word.c_str() + fits);
                if (Width(MP_TEXT_REGULAR, pixels, word.substr(0, next)) > room)
                    break;
                fits = next;
            }
            if (fits == 0)
                fits = MpTextCharBytes(word.c_str());
            rows->push_back(word.substr(0, fits));
            word = word.substr(fits);
            room = width;
        }
        row = word;
    }
    rows->push_back(row);
}

struct Row {
    const Line *line;  // whose name starts the row, or NULL for a row that goes on from the one above
    Colour colour;
    bool system;
    std::string text;
};

void DrawChat(float s)
{
    double now = Now();
    float shown = typing ? 1.0f : lines.empty() ? 0.0f : Fading(now - lines.back().when, kChatShown);
    if (shown <= 0.0f)
        return;
    fade = shown;
    int pixels = (int)roundf(16.5f * s);
    if (pixels < 11)
        pixels = 11;
    float left = roundf(28.0f * s), top = roundf(28.0f * s), width = roundf(470.0f * s);
    float padX = roundf(14.0f * s), padY = roundf(11.0f * s), gap = roundf(7.0f * s);
    float inner = width - padX * 2.0f, rowHeight = MpTextLineHeight(pixels);

    // the rows of the newest lines, as many as fit
    size_t most = typing ? 12 : 8;
    std::vector<Row> rows;
    for (size_t i = lines.size(); i-- > 0 && rows.size() < most;) {
        const Line &line = lines[i];
        bool system = line.name.empty();
        float name = system ? 0.0f : Width(MP_TEXT_SEMIBOLD, pixels, line.name) + gap;
        std::vector<std::string> cut;
        Wrap(pixels, line.text, inner - name, inner, &cut);
        for (size_t j = cut.size(); j-- > 0;) {
            Row row = {j == 0 ? &line : NULL, line.colour, system, cut[j]};
            rows.insert(rows.begin(), row);
        }
    }
    while (rows.size() > most)
        rows.erase(rows.begin());

    float inputHeight = typing ? roundf(9.0f * s) * 2.0f + rowHeight : 0.0f;
    float height = padY * 2.0f + rowHeight * rows.size() + inputHeight - (rows.empty() ? padY : 0.0f);
    Rounded(left, top, left + width, top + height, (int)roundf(14.0f * s), kPanel, kPanelAlpha);
    float y = top + padY;
    for (size_t i = 0; i < rows.size(); i++, y += rowHeight) {
        float x = left + padX;
        if (rows[i].line != NULL && !rows[i].system)
            x += Write(MP_TEXT_SEMIBOLD, pixels, rows[i].line->name, x, y, inner, rows[i].colour, 1.0f) + gap;
        Write(MP_TEXT_REGULAR, pixels, rows[i].text, x, y, left + padX + inner - x, kWhite, rows[i].system ? 0.55f : 0.92f);
    }
    if (typing) {
        if (!rows.empty()) {
            Plain(left + padX, y + roundf(4.0f * s), left + width - padX, y + roundf(4.0f * s) + 1.0f, kWhite, 0.14f);
            y += roundf(9.0f * s);
        }
        float x = left + padX;
        if (typed.empty()) {
            Write(MP_TEXT_REGULAR, pixels, french ? "Écris un message…" : "Say something…", x, y, inner, kWhite, 0.45f);
        } else {
            // the end of the line, if it's longer than the panel
            size_t from = 0;
            while (Width(MP_TEXT_REGULAR, pixels, typed.substr(from)) > inner - 4.0f * s)
                from += MpTextCharBytes(typed.c_str() + from);
            x += Write(MP_TEXT_REGULAR, pixels, typed.substr(from), x, y, 0.0f, kWhite, 0.95f);
        }
        if (fmod(now, 1.0) < 0.55)
            Plain(x + 1.0f, y + rowHeight * 0.18f, x + 1.0f + (s < 1.5f ? 1.5f : 2.0f), y + rowHeight * 0.84f, kWhite, 0.9f);
    }
    fade = 1.0f;
}

void DrawKills(float s, float screenWidth)
{
    double now = Now();
    while (!kills.empty() && now - kills.front().when >= kKillShown)
        kills.pop_front();
    int pixels = (int)roundf(15.0f * s), small = (int)roundf(12.5f * s);
    if (pixels < 10)
        pixels = 10;
    if (small < 9)
        small = 9;
    float padX = roundf(12.0f * s), padY = roundf(4.0f * s), gap = roundf(9.0f * s);
    // under the game's own display (the weapon, the clock, the money), which has that corner
    float rowHeight = MpTextLineHeight(pixels), y = roundf(222.0f * s);
    for (size_t i = 0; i < kills.size(); i++) {
        const Kill &kill = kills[i];
        fade = Fading(now - kill.when, kKillShown);
        float killer = kill.killer.empty() ? 0.0f : Width(MP_TEXT_SEMIBOLD, pixels, kill.killer) + gap;
        float weapon = Width(MP_TEXT_REGULAR, small, kill.weapon) + gap;
        float victim = Width(MP_TEXT_SEMIBOLD, pixels, kill.victim);
        float width = padX * 2.0f + killer + weapon + victim;
        float x = screenWidth - roundf(28.0f * s) - width;
        Rounded(x, y, x + width, y + rowHeight + padY * 2.0f, (int)roundf(9.0f * s), kPanel, kPanelAlpha);
        x += padX;
        if (!kill.killer.empty())
            x += Write(MP_TEXT_SEMIBOLD, pixels, kill.killer, x, y + padY, 0.0f, kill.killerColour, 1.0f) + gap;
        x += Write(MP_TEXT_REGULAR, small, kill.weapon, x, y + padY + (rowHeight - MpTextLineHeight(small)) * 0.5f, 0.0f,
                   kWhite, 0.55f) + gap;
        Write(MP_TEXT_SEMIBOLD, pixels, kill.victim, x, y + padY, 0.0f, kill.victimColour, 1.0f);
        y += rowHeight + padY * 2.0f + roundf(6.0f * s);
    }
    fade = 1.0f;
}

void DrawTags(float s)
{
    int pixels = (int)roundf(14.5f * s);
    if (pixels < 10)
        pixels = 10;
    float padX = roundf(9.0f * s), padY = roundf(2.0f * s), dot = roundf(4.0f * s), rowHeight = MpTextLineHeight(pixels);
    for (size_t i = 0; i < tags.size(); i++) {
        const Tag &tag = tags[i];
        if (tag.distance >= kTagFar)
            continue;
        fade = tag.distance > kTagFar - kTagFades ? (kTagFar - tag.distance) / kTagFades : 1.0f;
        float name = Width(MP_TEXT_SEMIBOLD, pixels, tag.name);
        float width = padX * 2.0f + dot * 2.0f + roundf(6.0f * s) + name;
        float x = roundf(tag.x - width * 0.5f), y = roundf(tag.y - rowHeight - padY * 2.0f - 6.0f * s);
        Rounded(x, y, x + width, y + rowHeight + padY * 2.0f, (int)roundf(8.0f * s), kPanel, kPanelAlpha);
        float middle = y + padY + rowHeight * 0.5f;
        Rounded(x + padX, middle - dot, x + padX + dot * 2.0f, middle + dot, (int)dot, tag.colour, 1.0f);
        Write(MP_TEXT_SEMIBOLD, pixels, tag.name, x + padX + dot * 2.0f + roundf(6.0f * s), y + padY, 0.0f, kWhite, 1.0f);
    }
    fade = 1.0f;
}

// The text with its right edge at x.
void WriteRight(int font, int pixels, const std::string &text, float x, float y, Colour colour, float alpha)
{
    Write(font, pixels, text, x - Width(font, pixels, text), y, 0.0f, colour, alpha);
}

void DrawScores(float s, float screenWidth, float screenHeight)
{
    int pixels = (int)roundf(16.0f * s), small = (int)roundf(12.5f * s), title = (int)roundf(20.0f * s);
    if (pixels < 11)
        pixels = 11;
    if (small < 9)
        small = 9;
    if (title < 13)
        title = 13;
    size_t shown = scores.size() < 20 ? scores.size() : 20;
    float width = roundf(560.0f * s), pad = roundf(22.0f * s), rowHeight = roundf(30.0f * s);
    float head = roundf(86.0f * s);
    float height = head + rowHeight * shown + roundf(14.0f * s);
    float left = roundf((screenWidth - width) * 0.5f), top = roundf((screenHeight - height) * 0.42f);
    Rounded(left, top, left + width, top + height, (int)roundf(16.0f * s), kPanel, 0.82f);

    char count[64];
    snprintf(count, sizeof(count), french ? "%d en ligne" : "%d online", scoresTotal);
    Write(MP_TEXT_SEMIBOLD, title, french ? "Joueurs" : "Players", left + pad, top + roundf(16.0f * s), 0.0f, kWhite, 1.0f);
    WriteRight(MP_TEXT_REGULAR, pixels, count, left + width - pad, top + roundf(20.0f * s), kWhite, 0.55f);

    // the columns: the name, then the numbers, their right edges there
    float kills = left + width - pad - roundf(190.0f * s), deaths = left + width - pad - roundf(95.0f * s);
    float ping = left + width - pad;
    float labels = top + roundf(56.0f * s);
    Write(MP_TEXT_REGULAR, small, french ? "JOUEUR" : "PLAYER", left + pad, labels, 0.0f, kWhite, 0.45f);
    WriteRight(MP_TEXT_REGULAR, small, "KILLS", kills, labels, kWhite, 0.45f);
    WriteRight(MP_TEXT_REGULAR, small, french ? "MORTS" : "DEATHS", deaths, labels, kWhite, 0.45f);
    WriteRight(MP_TEXT_REGULAR, small, "PING", ping, labels, kWhite, 0.45f);
    Plain(left + pad, top + head - roundf(6.0f * s), left + width - pad, top + head - roundf(6.0f * s) + 1.0f, kWhite, 0.14f);

    float y = top + head, dot = roundf(4.0f * s), text = (rowHeight - MpTextLineHeight(pixels)) * 0.5f;
    // the player's own line is always on the board: when it is further down than the board is long (the server
    // sends it after the first players), it takes the last row
    size_t ownRow = scores.size();
    for (size_t i = shown; i < scores.size(); i++) {
        if (scores[i].id == scoresOwn)
            ownRow = i;
    }
    for (size_t i = 0; i < shown; i++, y += rowHeight) {
        const Score &score = scores[i + 1 == shown && ownRow < scores.size() ? ownRow : i];
        if (score.id == scoresOwn)
            Rounded(left + pad * 0.5f, y, left + width - pad * 0.5f, y + rowHeight, (int)roundf(8.0f * s), kWhite, 0.08f);
        float middle = y + rowHeight * 0.5f;
        Rounded(left + pad, middle - dot, left + pad + dot * 2.0f, middle + dot, (int)dot, ColourOf(score.id), 1.0f);
        Write(MP_TEXT_SEMIBOLD, pixels, score.name, left + pad + dot * 2.0f + roundf(10.0f * s), y + text,
              kills - roundf(70.0f * s) - (left + pad + dot * 2.0f + roundf(10.0f * s)), kWhite, 1.0f);
        char number[16];
        snprintf(number, sizeof(number), "%d", score.kills);
        WriteRight(MP_TEXT_REGULAR, pixels, number, kills, y + text, kWhite, 0.92f);
        snprintf(number, sizeof(number), "%d", score.deaths);
        WriteRight(MP_TEXT_REGULAR, pixels, number, deaths, y + text, kWhite, 0.92f);
        snprintf(number, sizeof(number), "%d ms", score.ping);
        WriteRight(MP_TEXT_REGULAR, pixels, number, ping, y + text, kWhite, 0.55f);
    }
}

const char *WeaponName(int weapon)
{
    switch (weapon) {
    case 0: return "FIST";
    case 1: return "BRASS KNUCKLES";
    case 2: return "GOLF CLUB";
    case 3: return "NIGHTSTICK";
    case 4: return "KNIFE";
    case 5: return "BAT";
    case 6: return "SHOVEL";
    case 7: return "POOL CUE";
    case 8: return "KATANA";
    case 9: return "CHAINSAW";
    case 16: return "GRENADE";
    case 17: return "TEAR GAS";
    case 18: return "MOLOTOV";
    case 22: return "PISTOL";
    case 23: return "SILENCED";
    case 24: return "DEAGLE";
    case 25: return "SHOTGUN";
    case 26: return "SAWN-OFF";
    case 27: return "COMBAT SHOTGUN";
    case 28: return "UZI";
    case 29: return "MP5";
    case 30: return "AK-47";
    case 31: return "M4";
    case 32: return "TEC-9";
    case 33: return "RIFLE";
    case 34: return "SNIPER";
    case 35:
    case 36: return "ROCKET";
    case 37: return "FLAMETHROWER";
    case 38: return "MINIGUN";
    case 39: return "SATCHEL";
    case 41: return "SPRAY";
    case 42: return "EXTINGUISHER";
    case 49: return "VEHICLE";
    case 51: return "EXPLOSION";
    default: return "";
    }
}

}  // namespace

// the lines in the game's own fonts of the frame being built (ui.h)
static std::vector<MpUiGameText> gameTexts;

int MpUiStart(const char *folder)
{
    started = MpTextInit(folder);
    const char *names[] = {"GTASA_MP_LANG", "LC_ALL", "LC_MESSAGES", "LANG"};
    for (int i = 0; i < 4; i++) {
        const char *value = getenv(names[i]);
        if (value != NULL && value[0] != '\0') {
            french = strncmp(value, "fr", 2) == 0;
            break;
        }
    }
    return started ? 1 : 0;
}

void MpUiChatLine(unsigned id, const char *name, const char *text)
{
    Line line = {name, ColourOf(id), text, Now()};
    if (line.name.empty())
        line.name = "?";
    lines.push_back(line);
    if (lines.size() > kMaxLines)
        lines.pop_front();
}

void MpUiSystemLine(const char *text)
{
    Line line = {"", kWhite, text, Now()};
    lines.push_back(line);
    if (lines.size() > kMaxLines)
        lines.pop_front();
}

void MpUiPresence(const char *name, int joined)
{
    std::string line = name;
    if (french)
        line += joined ? " a rejoint la partie" : " a quitté la partie";
    else
        line += joined ? " joined" : " left";
    MpUiSystemLine(line.c_str());
}

void MpUiKill(unsigned killer, const char *killerName, int weapon, unsigned victim, const char *victimName)
{
    Kill kill;
    kill.killer = killer != 0 && killer != victim ? killerName : "";
    kill.weapon = kill.killer.empty() ? "💀" : WeaponName(weapon);
    kill.victim = victimName;
    kill.killerColour = ColourOf(killer);
    kill.victimColour = ColourOf(victim);
    kill.when = Now();
    kills.push_back(kill);
    if (kills.size() > 5)
        kills.pop_front();
}

void MpUiClearTags(void)
{
    tags.clear();
}

void MpUiTag(unsigned id, const char *name, float x, float y, float distance)
{
    Tag tag = {name, ColourOf(id), x, y, distance};
    tags.push_back(tag);
}

int MpUiKeyDown(int key)
{
    if (!started)
        return 0;
    if (!typing) {
        if (key == MP_KEY_SCORES)
            scoresShown = true;
        if (key != MP_KEY_OPEN)
            return 0;
        typing = true;
        skipOpeningKey = true;
        typed.clear();
        return 1;
    }
    skipOpeningKey = false;
    if (key == MP_KEY_ENTER) {
        if (!typed.empty())
            sent.push_back(typed);
        typing = false;
    } else if (key == MP_KEY_ESCAPE) {
        typing = false;
    } else if (key == MP_KEY_BACKSPACE && !typed.empty()) {
        // the last character, and with it what it was joined to: an emoji can be several
        for (;;) {
            size_t at = typed.size() - 1;
            while (at > 0 && ((unsigned char)typed[at] & 0xc0) == 0x80)
                at--;
            std::string last = typed.substr(at);
            typed.erase(at);
            bool joined = last == "\xef\xb8\x8f" || last == "\xe2\x80\x8d" ||            // a selector, a joiner
                          (last.size() == 4 && last.compare(0, 3, "\xf0\x9f\x8f") == 0 &&  // a skin
                           (unsigned char)last[3] >= 0xbb);
            bool joins = typed.size() >= 3 && typed.compare(typed.size() - 3, 3, "\xe2\x80\x8d") == 0;
            if (typed.empty() || (!joined && !joins))
                break;
        }
    }
    return 1;
}

void MpUiKeyUp(int key)
{
    if (key == MP_KEY_SCORES)
        scoresShown = false;
}

void MpUiSetScores(const MpUiScore *rows, int count, int total, unsigned own)
{
    scores.clear();
    for (int i = 0; i < count; i++) {
        Score score = {rows[i].id, rows[i].name, rows[i].kills, rows[i].deaths, rows[i].ping};
        scores.push_back(score);
    }
    scoresTotal = total;
    scoresOwn = own;
}

int MpUiFrench(void)
{
    return french ? 1 : 0;
}

int MpUiScoresShown(void)
{
    return scoresShown ? 1 : 0;
}

void MpUiTyped(const char *text)
{
    if (!typing)
        return;
    if (skipOpeningKey) {
        skipOpeningKey = false;
        if ((text[0] == 't' || text[0] == 'T') && text[1] == '\0')
            return;
    }
    for (const char *at = text; *at != '\0' && Characters(typed) < kMaxCharacters;) {
        int bytes = MpTextCharBytes(at);
        if ((unsigned char)*at >= 0x20)
            typed.append(at, bytes);
        at += bytes;
    }
}

int MpUiTyping(void)
{
    return typing ? 1 : 0;
}

int MpUiTakeSent(char *text, int size)
{
    if (sent.empty())
        return 0;
    snprintf(text, size, "%s", sent.front().c_str());
    sent.pop_front();
    return 1;
}

const MpUiQuad *MpUiBuild(int width, int height, int *count)
{
    quads.clear();
    gameTexts.clear();
    if (started && width > 0 && height > 0) {
        float s = height / 900.0f;
        MpScriptDraw(width, height);  // the gamemode's own, under the chat
        fade = 1.0f;
        DrawTags(s);
        DrawKills(s, (float)width);
        DrawChat(s);
        if (scoresShown)
            DrawScores(s, (float)width, (float)height);
    }
    *count = (int)quads.size();
    return quads.empty() ? NULL : &quads[0];
}

int MpUiPages(void)
{
    return MpTextPages();
}

int MpUiPageSize(void)
{
    return MP_TEXT_PAGE;
}

const unsigned char *MpUiPage(int page)
{
    return MpTextPage(page);
}

int MpUiPageChanged(int page)
{
    return MpTextPageChanged(page) ? 1 : 0;
}

// What a display script draws with (ui_draw.h), into the frame being built.
static Colour ColourOfNumber(unsigned colour)
{
    Colour made = {(unsigned char)(colour >> 24), (unsigned char)(colour >> 16), (unsigned char)(colour >> 8)};
    return made;
}

void MpUiDrawRect(float x0, float y0, float x1, float y1, int radius, unsigned colour)
{
    if (!started)
        return;
    fade = 1.0f;
    Rounded(x0, y0, x1, y1, radius, ColourOfNumber(colour), (colour & 255) / 255.0f);
}

float MpUiDrawText(bool bold, int pixels, const char *text, float x, float y, unsigned colour)
{
    if (!started)
        return 0.0f;
    fade = 1.0f;
    return Write(bold ? MP_TEXT_SEMIBOLD : MP_TEXT_REGULAR, pixels, text, x, y, 0.0f, ColourOfNumber(colour),
                 (colour & 255) / 255.0f);
}

float MpUiTextWidth(bool bold, int pixels, const char *text)
{
    return started ? Width(bold ? MP_TEXT_SEMIBOLD : MP_TEXT_REGULAR, pixels, text) : 0.0f;
}

// ---- the game's own fonts, and the gamemode's images ----

static float (*gameTextWidth)(int font, float size, const char *text);

struct Image {
    std::string name;
    std::vector<unsigned char> pixels;
    int width, height, version;
};
static std::vector<Image> images;
static int imageVersions;

const MpUiGameText *MpUiGameTexts(int *count)
{
    *count = (int)gameTexts.size();
    return gameTexts.empty() ? NULL : &gameTexts[0];
}

void MpUiSetGameTextWidth(float (*width)(int font, float size, const char *text))
{
    gameTextWidth = width;
}

// What the game's fonts can write of a line: its ASCII, without the `~` its text takes as a command.
static void GameLine(const char *text, char *line, size_t size)
{
    size_t length = 0;
    for (const unsigned char *in = (const unsigned char *)text; *in != 0 && length + 1 < size;) {
        int bytes = MpTextCharBytes((const char *)in);
        line[length++] = bytes > 1 ? '?' : *in == '~' || *in < 32 ? ' ' : (char)*in;
        in += bytes;
    }
    line[length] = 0;
}

float MpUiGameTextWidth(int font, float size, const char *text)
{
    if (gameTextWidth == NULL || font < 0 || font > MP_UI_FONT_TITLE)
        return 0.0f;
    char line[160];
    GameLine(text, line, sizeof(line));
    return gameTextWidth(font, size, line);
}

float MpUiDrawGameText(int font, float size, const char *text, float x, float y, unsigned colour, int outline)
{
    if (!started || font < 0 || font > MP_UI_FONT_TITLE)
        return 0.0f;
    MpUiGameText line = {x, y, size, font, outline < 0 ? 0 : outline > 4 ? 4 : outline,
                         (unsigned char)(colour >> 24), (unsigned char)(colour >> 16), (unsigned char)(colour >> 8),
                         (unsigned char)colour, {0}};
    GameLine(text, line.text, sizeof(line.text));
    // how wide it is with the spaces at its end, which the game doesn't write (nor a line that ends with one)
    float width = gameTextWidth != NULL ? gameTextWidth(font, size, line.text) : 0.0f;
    for (size_t length = strlen(line.text); length > 0 && line.text[length - 1] == ' '; length--)
        line.text[length - 1] = 0;
    if (line.text[0] == 0)
        return width;
    MpUiQuad quad = {x, y, x, y, (float)gameTexts.size(), 0.0f, 0.0f, 0.0f, MP_UI_PAGE_GAME_TEXT, 0, 0, 0, 0};
    gameTexts.push_back(line);
    quads.push_back(quad);
    return width;
}

void MpUiImage(const char *name, const unsigned char *rgba, int width, int height)
{
    if (width < 1 || height < 1 || width > 2048 || height > 2048)
        return;
    size_t found = 0;
    while (found < images.size() && images[found].name != name)
        found++;
    if (found == images.size()) {
        if (images.size() >= MP_UI_MAX_IMAGES)
            return;
        images.push_back(Image());
        images[found].name = name;
    }
    images[found].pixels.assign(rgba, rgba + (size_t)width * height * 4);
    images[found].width = width;
    images[found].height = height;
    images[found].version = ++imageVersions;
}

void MpUiImagesClear(void)
{
    images.clear();
}

int MpUiImages(void)
{
    return (int)images.size();
}

const unsigned char *MpUiImagePixels(int index, int *width, int *height, int *version)
{
    if (index < 0 || index >= (int)images.size())
        return NULL;
    *width = images[index].width;
    *height = images[index].height;
    *version = images[index].version;
    return &images[index].pixels[0];
}

bool MpUiDrawImage(const char *name, float x0, float y0, float x1, float y1, unsigned colour)
{
    if (!started)
        return false;
    for (size_t index = 0; index < images.size(); index++) {
        if (images[index].name != name)
            continue;
        MpUiQuad quad = {x0, y0, x1, y1, 0.0f, 0.0f, 1.0f, 1.0f, MP_UI_PAGE_IMAGE + (int)index,
                         (unsigned char)(colour >> 24), (unsigned char)(colour >> 16), (unsigned char)(colour >> 8),
                         (unsigned char)colour};
        quads.push_back(quad);
        return true;
    }
    return false;
}
