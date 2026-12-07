// The gamemode's display scripts (script.h).
#include "script.h"
#include "ui_draw.h"

#include "../thirdparty/quickjs/quickjs.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

typedef std::chrono::steady_clock Clock;

// A script's memory and time are bounded: a script that loops is cut, not the game.
const size_t kMemory = 64 * 1024 * 1024;
const size_t kStack = 512 * 1024;
const std::chrono::milliseconds kLoadTime(200);
const std::chrono::milliseconds kCallTime(8);
// what a frame may draw
const int kMaxDrawn = 4000;

JSRuntime *runtime;
JSContext *context;
struct Handler {
    std::string script;
    std::string event;
    JSValue function;
};
std::vector<Handler> handlers;
std::string loading;  // the script being run for the first time: what it registers is its own
bool drawing;         // a frame is being built: the only time a script draws
int drawn;
Clock::time_point deadline;
Clock::time_point lastFrame;
Clock::time_point lastError;
float playerPosition[3], playerVelocity[3], playerHeading;
int playerInVehicle, playerHealth, playerArmour;
double serverClock = -1.0;
int screenWidth, screenHeight;
int mouseX, mouseY;
bool focused;  // a script has the keyboard and the mouse
std::vector<std::pair<std::string, std::string> > sent;  // what the scripts say to the gamemode, not taken yet
// what a script may say to the gamemode: the server passes on twenty a second
const size_t kMaxSent = 32;
const size_t kMaxSentBytes = 1000;

int Interrupt(JSContext *, void *)
{
    return Clock::now() > deadline;
}

// What went wrong in a script, said in the log; no more than a few a second, as a frame handler fails every frame.
void Report(const char *where)
{
    JSValue error = JS_GetException(context);
    Clock::time_point now = Clock::now();
    if (now - lastError > std::chrono::milliseconds(500)) {
        lastError = now;
        const char *text = JS_ToCString(context, error);
        fprintf(stderr, "mp: script %s: %s\n", where, text != NULL ? text : "error");
        if (text != NULL)
            JS_FreeCString(context, text);
    }
    JS_FreeValue(context, error);
}

double Number(JSValueConst value, double otherwise)
{
    double number = otherwise;
    if (!JS_IsNumber(value) || JS_ToFloat64(context, &number, value) != 0 || !std::isfinite(number))
        return otherwise;
    return number;
}

// "#rgb", "#rrggbb", "#rrggbbaa", or a number 0xRRGGBBAA; white otherwise.
unsigned ColourOf(JSValueConst value)
{
    if (JS_IsNumber(value))
        return (unsigned)(long long)Number(value, 4294967295.0);
    unsigned colour = 0xffffffffu;
    if (!JS_IsString(value))
        return colour;
    const char *text = JS_ToCString(context, value);
    if (text == NULL)
        return colour;
    size_t length = strlen(text);
    if (text[0] == '#' && (length == 4 || length == 7 || length == 9)) {
        unsigned digits[8] = {15, 15, 15, 15, 15, 15, 15, 15};
        bool good = true;
        for (size_t i = 1; i < length && good; i++) {
            char c = text[i];
            unsigned digit = c >= '0' && c <= '9' ? (unsigned)(c - '0')
                             : c >= 'a' && c <= 'f' ? (unsigned)(c - 'a' + 10)
                             : c >= 'A' && c <= 'F' ? (unsigned)(c - 'A' + 10) : 16;
            good = digit < 16;
            if (length == 4)
                digits[(i - 1) * 2] = digits[(i - 1) * 2 + 1] = digit;
            else
                digits[i - 1] = digit;
        }
        if (good) {
            colour = 0;
            for (int i = 0; i < 8; i++)
                colour = (colour << 4) | digits[i];
        }
    }
    JS_FreeCString(context, text);
    return colour;
}

// sao.on(name, handler): "frame" is every frame (it gets the seconds since the last one, and is where to draw);
// any other name is what the gamemode tells (it gets the data).
JSValue On(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    if (argc < 2 || !JS_IsString(argv[0]) || !JS_IsFunction(ctx, argv[1]) || handlers.size() >= 1024)
        return JS_UNDEFINED;
    const char *name = JS_ToCString(ctx, argv[0]);
    if (name != NULL) {
        Handler handler = {loading, name, JS_DupValue(ctx, argv[1])};
        handlers.push_back(handler);
        JS_FreeCString(ctx, name);
    }
    return JS_UNDEFINED;
}

// sao.rect(x, y, width, height, colour, radius)
JSValue Rect(JSContext *, JSValueConst, int argc, JSValueConst *argv)
{
    if (!drawing || argc < 4 || ++drawn > kMaxDrawn)
        return JS_UNDEFINED;
    float x = (float)Number(argv[0], 0.0), y = (float)Number(argv[1], 0.0);
    float width = (float)Number(argv[2], 0.0), height = (float)Number(argv[3], 0.0);
    if (width <= 0.0f || height <= 0.0f)
        return JS_UNDEFINED;
    unsigned colour = argc > 4 ? ColourOf(argv[4]) : 0xffffffffu;
    int radius = argc > 5 ? (int)Number(argv[5], 0.0) : 0;
    MpUiDrawRect(x, y, x + width, y + height, radius < 0 ? 0 : radius > 64 ? 64 : radius, colour);
    return JS_UNDEFINED;
}

bool Flag(JSValueConst options, const char *name)
{
    if (!JS_IsObject(options))
        return false;
    JSValue value = JS_GetPropertyStr(context, options, name);
    bool set = JS_ToBool(context, value) > 0;
    JS_FreeValue(context, value);
    return set;
}

// sao.text(text, x, y, size, colour, {align: "left" | "center" | "right", bold}): the text's width
JSValue Text(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    if (!drawing || argc < 3 || ++drawn > kMaxDrawn)
        return JS_NewFloat64(ctx, 0.0);
    const char *text = JS_ToCString(ctx, argv[0]);
    if (text == NULL)
        return JS_NewFloat64(ctx, 0.0);
    float x = (float)Number(argv[1], 0.0), y = (float)Number(argv[2], 0.0);
    int size = argc > 3 ? (int)Number(argv[3], 18.0) : 18;
    size = size < 6 ? 6 : size > 200 ? 200 : size;
    unsigned colour = argc > 4 ? ColourOf(argv[4]) : 0xffffffffu;
    bool bold = argc > 5 && Flag(argv[5], "bold");
    float width = MpUiTextWidth(bold, size, text);
    if (argc > 5 && JS_IsObject(argv[5])) {
        JSValue align = JS_GetPropertyStr(ctx, argv[5], "align");
        const char *how = JS_IsString(align) ? JS_ToCString(ctx, align) : NULL;
        if (how != NULL) {
            if (strcmp(how, "center") == 0)
                x -= width * 0.5f;
            else if (strcmp(how, "right") == 0)
                x -= width;
            JS_FreeCString(ctx, how);
        }
        JS_FreeValue(ctx, align);
    }
    MpUiDrawText(bold, size, text, x, y, colour);
    JS_FreeCString(ctx, text);
    return JS_NewFloat64(ctx, width);
}

// sao.measure(text, size, bold): how wide the text would be
JSValue Measure(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    const char *text = argc > 0 ? JS_ToCString(ctx, argv[0]) : NULL;
    if (text == NULL)
        return JS_NewFloat64(ctx, 0.0);
    int size = argc > 1 ? (int)Number(argv[1], 18.0) : 18;
    size = size < 6 ? 6 : size > 200 ? 200 : size;
    float width = MpUiTextWidth(argc > 2 && JS_ToBool(ctx, argv[2]) > 0, size, text);
    JS_FreeCString(ctx, text);
    return JS_NewFloat64(ctx, width);
}

// sao.time(): the server's clock in milliseconds, the one the gamemode's times are on; -1 when unknown
JSValue Time(JSContext *ctx, JSValueConst, int, JSValueConst *)
{
    return JS_NewFloat64(ctx, serverClock);
}

// sao.log(...): a line in the game's log
JSValue Log(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    std::string line;
    for (int i = 0; i < argc; i++) {
        const char *text = JS_ToCString(ctx, argv[i]);
        if (text != NULL) {
            line += i > 0 ? " " : "";
            line += text;
            JS_FreeCString(ctx, text);
        }
    }
    fprintf(stderr, "mp: script says: %.400s\n", line.c_str());
    return JS_UNDEFINED;
}

// sao.focus(on): the keyboard and the mouse are the scripts' (a menu), with the pointer shown, or the game's again
JSValue Focus(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    bool on = argc > 0 && JS_ToBool(ctx, argv[0]) > 0;
    if (on != focused)
        fprintf(stderr, "mp: script %s the keyboard and the mouse\n", on ? "takes" : "gives back");
    focused = on;
    return JS_UNDEFINED;
}

// sao.send(name, data): said to the gamemode, which gets it as this player's word; true when it was taken
JSValue Send(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    if (argc < 1 || !JS_IsString(argv[0]) || sent.size() >= kMaxSent)
        return JS_FALSE;
    const char *name = JS_ToCString(ctx, argv[0]);
    if (name == NULL)
        return JS_FALSE;
    std::string json = "null";
    if (argc > 1 && !JS_IsUndefined(argv[1])) {
        JSValue text = JS_JSONStringify(ctx, argv[1], JS_UNDEFINED, JS_UNDEFINED);
        const char *chars = JS_IsString(text) ? JS_ToCString(ctx, text) : NULL;
        if (chars != NULL) {
            json = chars;
            JS_FreeCString(ctx, chars);
        }
        if (JS_IsException(text))
            JS_FreeValue(ctx, JS_GetException(ctx));
        JS_FreeValue(ctx, text);
    }
    size_t length = strlen(name);
    bool good = length > 0 && length <= 60 && json.size() <= kMaxSentBytes;
    if (good)
        sent.push_back(std::make_pair(std::string(name), json));
    JS_FreeCString(ctx, name);
    return JS_NewBool(ctx, good);
}

void Set(JSValueConst object, const char *name, double value)
{
    JS_SetPropertyStr(context, object, name, JS_NewFloat64(context, value));
}

// What the scripts read without asking: sao.screen and sao.player, set anew each frame.
void Refresh()
{
    JSValue global = JS_GetGlobalObject(context);
    JSValue sao = JS_GetPropertyStr(context, global, "sao");
    JSValue screen = JS_NewObject(context);
    Set(screen, "width", screenWidth);
    Set(screen, "height", screenHeight);
    Set(screen, "scale", screenHeight / 900.0);  // what the chat is drawn to
    JS_SetPropertyStr(context, sao, "screen", screen);
    JSValue player = JS_NewObject(context);
    Set(player, "x", playerPosition[0]);
    Set(player, "y", playerPosition[1]);
    Set(player, "z", playerPosition[2]);
    Set(player, "heading", playerHeading);
    Set(player, "speed", std::sqrt(playerVelocity[0] * playerVelocity[0] + playerVelocity[1] * playerVelocity[1] +
                                   playerVelocity[2] * playerVelocity[2]));  // metres a second
    Set(player, "health", playerHealth);
    Set(player, "armour", playerArmour);
    JS_SetPropertyStr(context, player, "inVehicle", JS_NewBool(context, playerInVehicle != 0));
    JS_SetPropertyStr(context, sao, "player", player);
    JSValue mouse = JS_NewObject(context);
    Set(mouse, "x", mouseX);
    Set(mouse, "y", mouseY);
    JS_SetPropertyStr(context, sao, "mouse", mouse);
    JS_SetPropertyStr(context, sao, "focused", JS_NewBool(context, focused));
    JS_FreeValue(context, sao);
    JS_FreeValue(context, global);
}

void Start()
{
    runtime = JS_NewRuntime();
    JS_SetMemoryLimit(runtime, kMemory);
    JS_SetMaxStackSize(runtime, kStack);
    JS_SetInterruptHandler(runtime, Interrupt, NULL);
    // the language and nothing else: no file, no network, no module, no program's own objects
    context = JS_NewContextRaw(runtime);
    JS_AddIntrinsicBaseObjects(context);
    JS_AddIntrinsicDate(context);
    JS_AddIntrinsicEval(context);
    JS_AddIntrinsicRegExp(context);
    JS_AddIntrinsicJSON(context);
    JS_AddIntrinsicMapSet(context);
    JS_AddIntrinsicTypedArrays(context);
    JS_AddIntrinsicPromise(context);
    JSValue global = JS_GetGlobalObject(context);
    JSValue sao = JS_NewObject(context);
    JS_SetPropertyStr(context, sao, "on", JS_NewCFunction(context, On, "on", 2));
    JS_SetPropertyStr(context, sao, "rect", JS_NewCFunction(context, Rect, "rect", 6));
    JS_SetPropertyStr(context, sao, "text", JS_NewCFunction(context, Text, "text", 6));
    JS_SetPropertyStr(context, sao, "measure", JS_NewCFunction(context, Measure, "measure", 3));
    JS_SetPropertyStr(context, sao, "time", JS_NewCFunction(context, Time, "time", 0));
    JS_SetPropertyStr(context, sao, "log", JS_NewCFunction(context, Log, "log", 1));
    JS_SetPropertyStr(context, sao, "focus", JS_NewCFunction(context, Focus, "focus", 1));
    JS_SetPropertyStr(context, sao, "send", JS_NewCFunction(context, Send, "send", 2));
    JS_SetPropertyStr(context, global, "sao", sao);
    JS_FreeValue(context, global);
    Refresh();
}

void Forget(const std::string &script)
{
    for (size_t i = handlers.size(); i-- > 0;) {
        if (handlers[i].script == script) {
            JS_FreeValue(context, handlers[i].function);
            handlers.erase(handlers.begin() + (long)i);
        }
    }
}

// Calls the handlers of that name with one argument, each within its time.
void Call(const char *event, JSValue argument)
{
    // a handler may register others: those wait for the next time
    size_t count = handlers.size();
    for (size_t i = 0; i < count && i < handlers.size(); i++) {
        if (handlers[i].event != event)
            continue;
        std::string where = handlers[i].script + " (" + event + ")";
        JSValue function = JS_DupValue(context, handlers[i].function);
        deadline = Clock::now() + kCallTime;
        JSValue result = JS_Call(context, function, JS_UNDEFINED, 1, &argument);
        if (JS_IsException(result))
            Report(where.c_str());
        JS_FreeValue(context, result);
        JS_FreeValue(context, function);
    }
    JS_FreeValue(context, argument);
    // what the handlers left to be done after them (promises)
    JSContext *other;
    deadline = Clock::now() + kCallTime;
    while (JS_ExecutePendingJob(runtime, &other) > 0) {
    }
}

}  // namespace

void MpScriptReset(void)
{
    if (runtime == NULL)
        return;
    for (size_t i = 0; i < handlers.size(); i++)
        JS_FreeValue(context, handlers[i].function);
    handlers.clear();
    focused = false;
    sent.clear();
    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
    runtime = NULL;
    context = NULL;
    fprintf(stderr, "mp: scripts forgotten\n");
}

void MpScriptLoad(const char *name, const char *source, size_t length)
{
    if (runtime == NULL)
        Start();
    Forget(name);
    focused = false;  // a script that comes again starts with no menu open
    // in a function of its own, so that one script's names aren't another's
    std::string wrapped = "(function () {\n" + std::string(source, length) + "\n})();";
    loading = name;
    deadline = Clock::now() + kLoadTime;
    JSValue result = JS_Eval(context, wrapped.c_str(), wrapped.size(), name, JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(result))
        Report(name);
    JS_FreeValue(context, result);
    loading.clear();
    fprintf(stderr, "mp: script %s, %u bytes, %u handlers in all\n", name, (unsigned)length, (unsigned)handlers.size());
}

void MpScriptTell(const char *name, const char *json, size_t length)
{
    if (runtime == NULL)
        return;
    JSValue data = JS_ParseJSON(context, json, length, name);
    if (JS_IsException(data)) {
        Report(name);
        return;
    }
    Call(name, data);
}

void MpScriptKey(const char *key, int down, int repeat)
{
    if (runtime == NULL || handlers.empty())
        return;
    JSValue event = JS_NewObject(context);
    JS_SetPropertyStr(context, event, "key", JS_NewString(context, key));
    JS_SetPropertyStr(context, event, "down", JS_NewBool(context, down != 0));
    JS_SetPropertyStr(context, event, "repeat", JS_NewBool(context, repeat != 0));
    Call("key", event);
}

void MpScriptMouse(int x, int y)
{
    mouseX = x;
    mouseY = y;
}

void MpScriptClick(int button, int down)
{
    if (runtime == NULL || handlers.empty())
        return;
    JSValue event = JS_NewObject(context);
    Set(event, "x", mouseX);
    Set(event, "y", mouseY);
    JS_SetPropertyStr(context, event, "button",
                      JS_NewString(context, button == 1 ? "right" : button == 2 ? "middle" : "left"));
    JS_SetPropertyStr(context, event, "down", JS_NewBool(context, down != 0));
    Call("click", event);
}

void MpScriptWheel(int notches)
{
    if (runtime != NULL && !handlers.empty())
        Call("wheel", JS_NewFloat64(context, notches));
}

void MpScriptTyped(const char *text)
{
    if (runtime != NULL && !handlers.empty())
        Call("text", JS_NewString(context, text));
}

int MpScriptFocused(void)
{
    return runtime != NULL && focused ? 1 : 0;
}

int MpScriptTakeSent(char *name, size_t nameSize, char *json, size_t jsonSize)
{
    if (sent.empty())
        return 0;
    snprintf(name, nameSize, "%s", sent.front().first.c_str());
    snprintf(json, jsonSize, "%s", sent.front().second.c_str());
    sent.erase(sent.begin());
    return 1;
}

void MpScriptSetPlayer(const float *position, const float *velocity, float heading, int inVehicle, int health,
                       int armour)
{
    for (int i = 0; i < 3; i++) {
        playerPosition[i] = position[i];
        playerVelocity[i] = velocity[i];
    }
    playerHeading = heading;
    playerInVehicle = inVehicle;
    playerHealth = health;
    playerArmour = armour;
}

void MpScriptSetClock(double serverMs)
{
    serverClock = serverMs;
}

void MpScriptDraw(int width, int height)
{
    if (runtime == NULL || handlers.empty())
        return;
    Clock::time_point now = Clock::now();
    double elapsed = lastFrame == Clock::time_point() ? 0.0 : std::chrono::duration<double>(now - lastFrame).count();
    lastFrame = now;
    screenWidth = width;
    screenHeight = height;
    Refresh();
    drawing = true;
    drawn = 0;
    Call("frame", JS_NewFloat64(context, elapsed > 0.25 ? 0.25 : elapsed));
    drawing = false;
}
