#include "ask.h"
#include "net.h"
#include "secrets.h"
#include "root_certs.h"
#include "colors.h"
#include <Arduino.h>
#include <ArduinoJson.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>

// what the task should do with a queue item. Only this file needs to know,
// everyone else just calls askSubmit, briefingRequest, nowPlayingRequest or artRequest
enum class RequestKind
{
    Ask,
    Briefing,
    NowPlaying,
    Art,
    Player,
    Game,
    Logo
};

struct Question
{
    RequestKind kind;
    char text[128]; // the question, the album id for art, the player action, the game delay, or "nhl/TOR/24" for a logo
};

static QueueHandle_t askQueue;

// one lock for all the results below, each is only held long enough to copy
static SemaphoreHandle_t answerLock;

// latest answer, shared between the ask task (core 0) and loop (core 1)
static Answer lastAnswer;
static unsigned long answerVersion = 0;

// latest briefing, same idea
static Briefing lastBriefing;
static unsigned long briefingCount = 0;

// what's playing on Spotify, polled every few seconds
static NowPlaying lastNowPlaying;
static unsigned long nowPlayingCount = 0;

// album art. Two buffers: the task downloads into its own, and only takes the lock for the
// quick copy into the shared one at the end. A slow download never holds up loop()
static uint16_t *artDownload = nullptr;
static uint16_t *artShared = nullptr;
static char artSharedId[32] = "";
static bool artOk = false;
static unsigned long artCount = 0;

// the last play, pause or skip
static bool playerOk = false;
static char playerReason[24] = "";
static unsigned long playerCount = 0;

// our teams' games, polled every few seconds while one's on
static GameState lastGame;
static unsigned long gameCount = 0;

// team logos, the same two-buffer idea as the album art. Sized for the big one, a small one
// just uses the start of it
static uint16_t *logoDownload = nullptr;
static uint16_t *logoShared = nullptr;
static char logoSharedKey[24] = "";
static bool logoOk = false;
static int logoSharedSize = 0;
static unsigned long logoCount = 0;

static void askTask(void *param);
static bool readyToSend();
static void secure(WiFiClientSecure &client);
static void printTlsError(WiFiClientSecure &client);
static void sendQuestion(const char *text);
static void fetchBriefing();
static void storeAnswer(const Answer &a);
static void storeFallback(const char *headline, const char *reply, const char *expr);
static void storeBriefing(const Briefing &b);
static void fetchNowPlaying();
static void storeNowPlaying(const NowPlaying &n);
static void fetchArt(const char *artId);
static void storeArt(const char *artId, bool ok);
static void sendPlayer(const char *action);
static void storePlayer(bool ok, const char *reason);
static void fetchGame(const char *delay);
static void storeGame(const GameState &g);
static void fetchLogo(const char *key);
static void storeLogo(const char *key, int size, bool ok);
static uint16_t colorFromHex(const char *hex);

void askStart()
{
    // queue and lock have to exist before the task starts using them
    // 4 deep: questions, briefings, now playing checks, covers and player commands all share it,
    // and a question shouldn't be turned away just because a cover and a pause are waiting
    askQueue = xQueueCreate(4, sizeof(Question));
    answerLock = xSemaphoreCreateMutex();

    // 28.8 KB each is a lot for the chip's own RAM, so they go in PSRAM like the frame does
    artDownload = (uint16_t *)ps_malloc(ART_BYTES);
    artShared = (uint16_t *)ps_malloc(ART_BYTES);
    if (artDownload == nullptr || artShared == nullptr)
    {
        Serial.println("no memory for album art, covers won't download");
    }
    logoDownload = (uint16_t *)ps_malloc(LOGO_MAX_BYTES);
    logoShared = (uint16_t *)ps_malloc(LOGO_MAX_BYTES);

    xTaskCreatePinnedToCore(askTask, "ask", 8192, nullptr, 1, nullptr, 0);
}

bool askSubmit(const char *question)
{
    Question q;
    q.kind = RequestKind::Ask;
    snprintf(q.text, sizeof(q.text), "%s", question);
    // 0 = don't wait if the queue is full, loop() must never block
    return xQueueSend(askQueue, &q, 0) == pdTRUE;
}

bool briefingRequest()
{
    Question q;
    q.kind = RequestKind::Briefing;
    q.text[0] = '\0';
    return xQueueSend(askQueue, &q, 0) == pdTRUE;
}

unsigned long askVersion()
{
    xSemaphoreTake(answerLock, portMAX_DELAY);
    unsigned long v = answerVersion;
    xSemaphoreGive(answerLock);
    return v;
}

void askLatest(Answer &out)
{
    // copy while holding the lock so the task can't overwrite it halfway through
    xSemaphoreTake(answerLock, portMAX_DELAY);
    out = lastAnswer;
    xSemaphoreGive(answerLock);
}

unsigned long briefingVersion()
{
    xSemaphoreTake(answerLock, portMAX_DELAY);
    unsigned long v = briefingCount;
    xSemaphoreGive(answerLock);
    return v;
}

void briefingLatest(Briefing &out)
{
    xSemaphoreTake(answerLock, portMAX_DELAY);
    out = lastBriefing;
    xSemaphoreGive(answerLock);
}

bool nowPlayingRequest()
{
    Question q;
    q.kind = RequestKind::NowPlaying;
    q.text[0] = '\0';
    return xQueueSend(askQueue, &q, 0) == pdTRUE;
}

unsigned long nowPlayingVersion()
{
    xSemaphoreTake(answerLock, portMAX_DELAY);
    unsigned long v = nowPlayingCount;
    xSemaphoreGive(answerLock);
    return v;
}

void nowPlayingLatest(NowPlaying &out)
{
    xSemaphoreTake(answerLock, portMAX_DELAY);
    out = lastNowPlaying;
    xSemaphoreGive(answerLock);
}

bool playerRequest(const char *action)
{
    Question q;
    q.kind = RequestKind::Player;
    snprintf(q.text, sizeof(q.text), "%s", action);
    return xQueueSend(askQueue, &q, 0) == pdTRUE;
}

unsigned long playerVersion()
{
    xSemaphoreTake(answerLock, portMAX_DELAY);
    unsigned long v = playerCount;
    xSemaphoreGive(answerLock);
    return v;
}

bool playerLatest(char *reason, size_t reasonSize)
{
    xSemaphoreTake(answerLock, portMAX_DELAY);
    snprintf(reason, reasonSize, "%s", playerReason);
    bool ok = playerOk;
    xSemaphoreGive(answerLock);
    return ok;
}

bool artRequest(const char *artId)
{
    Question q;
    q.kind = RequestKind::Art;
    snprintf(q.text, sizeof(q.text), "%s", artId);
    return xQueueSend(askQueue, &q, 0) == pdTRUE;
}

unsigned long artVersion()
{
    xSemaphoreTake(answerLock, portMAX_DELAY);
    unsigned long v = artCount;
    xSemaphoreGive(answerLock);
    return v;
}

bool artLatest(char *artId, size_t idSize, uint16_t *pixels)
{
    xSemaphoreTake(answerLock, portMAX_DELAY);
    snprintf(artId, idSize, "%s", artSharedId);
    bool ok = artOk;
    if (ok && pixels != nullptr)
    {
        memcpy(pixels, artShared, ART_BYTES);
    }
    xSemaphoreGive(answerLock);
    return ok;
}

bool gameRequest(int delayS)
{
    Question q;
    q.kind = RequestKind::Game;
    snprintf(q.text, sizeof(q.text), "%d", delayS);
    return xQueueSend(askQueue, &q, 0) == pdTRUE;
}

unsigned long gameVersion()
{
    xSemaphoreTake(answerLock, portMAX_DELAY);
    unsigned long v = gameCount;
    xSemaphoreGive(answerLock);
    return v;
}

void gameLatest(GameState &out)
{
    xSemaphoreTake(answerLock, portMAX_DELAY);
    out = lastGame;
    xSemaphoreGive(answerLock);
}

bool logoRequest(const char *league, const char *abbr, int size)
{
    Question q;
    q.kind = RequestKind::Logo;
    snprintf(q.text, sizeof(q.text), "%s/%s/%d", league, abbr, size);
    return xQueueSend(askQueue, &q, 0) == pdTRUE;
}

unsigned long logoVersion()
{
    xSemaphoreTake(answerLock, portMAX_DELAY);
    unsigned long v = logoCount;
    xSemaphoreGive(answerLock);
    return v;
}

bool logoLatest(char *key, size_t keySize, uint16_t *pixels, int size)
{
    xSemaphoreTake(answerLock, portMAX_DELAY);
    snprintf(key, keySize, "%s", logoSharedKey);
    // the size check matters: copying a big logo into a small logo's buffer would write
    // past the end of it
    bool ok = logoOk && logoSharedSize == size;
    if (ok && pixels != nullptr)
    {
        memcpy(pixels, logoShared, size * size * sizeof(uint16_t));
    }
    xSemaphoreGive(answerLock);
    return ok;
}

static void askTask(void *param)
{
    for (;;)
    {
        Question q;
        // sleeps here until loop() sends something
        if (xQueueReceive(askQueue, &q, portMAX_DELAY) == pdTRUE)
        {
            if (q.kind == RequestKind::Briefing)
            {
                Serial.printf("ask task got: briefing (core %d)\n", xPortGetCoreID());
                fetchBriefing();
            }
            else if (q.kind == RequestKind::Ask)
            {
                Serial.printf("ask task got: %s (core %d)\n", q.text, xPortGetCoreID());
                sendQuestion(q.text);
            }
            else if (q.kind == RequestKind::NowPlaying)
            {
                // no print here: it runs every 5 seconds and would bury everything else
                fetchNowPlaying();
            }
            else if (q.kind == RequestKind::Art)
            {
                fetchArt(q.text);
            }
            else if (q.kind == RequestKind::Player)
            {
                sendPlayer(q.text);
            }
            else if (q.kind == RequestKind::Game)
            {
                fetchGame(q.text); // no print, it runs every few seconds during a game
            }
            else if (q.kind == RequestKind::Logo)
            {
                fetchLogo(q.text);
            }
        }
    }
}

// Wi-Fi is up and the clock is set. Checking a certificate means checking its dates, so with
// the clock still at 1970 (the first seconds after Wi-Fi connects, before the time arrives)
// every certificate would look not valid yet. Reads time() directly rather than localNow(),
// which keeps its own cache and isn't meant to be shared with this task
static bool readyToSend()
{
    const time_t JAN_2024 = 1704067200;
    return isOnline() && time(nullptr) >= JAN_2024;
}

// every connection checks the server's certificate against the roots in root_certs.h,
// instead of trusting whatever answers
static void secure(WiFiClientSecure &client)
{
    client.setCACert(ROOT_CERTS);
}

// a negative status means the connection itself failed. If it was the certificate check,
// the TLS library says why ("certificate verify failed" and the like)
static void printTlsError(WiFiClientSecure &client)
{
    char why[100];
    if (client.lastError(why, sizeof(why)) != 0)
    {
        Serial.printf("  TLS: %s\n", why);
    }
}

// the only place that writes the shared answer
static void storeAnswer(const Answer &a)
{
    xSemaphoreTake(answerLock, portMAX_DELAY);
    lastAnswer = a;
    answerVersion++;
    xSemaphoreGive(answerLock);
}

// for the error cases: a canned line, no scene, no weather
static void storeFallback(const char *headline, const char *reply, const char *expr)
{
    Answer a;
    snprintf(a.headline, sizeof(a.headline), "%s", headline);
    snprintf(a.reply, sizeof(a.reply), "%s", reply);
    snprintf(a.expression, sizeof(a.expression), "%s", expr);
    snprintf(a.scene, sizeof(a.scene), "none");
    a.tempC = a.highC = a.lowC = NAN;
    storeAnswer(a);
}

// the only place that writes the shared briefing. A failed fetch still gets stored
// (with count 0) so whoever asked finds out it's over instead of waiting forever
static void storeBriefing(const Briefing &b)
{
    xSemaphoreTake(answerLock, portMAX_DELAY);
    lastBriefing = b;
    briefingCount++;
    xSemaphoreGive(answerLock);
}

// the only place that writes the shared album art. A failure still bumps the version,
// with ok false, so whoever asked can show a placeholder instead of waiting
static void storeArt(const char *artId, bool ok)
{
    xSemaphoreTake(answerLock, portMAX_DELAY);
    if (ok)
    {
        memcpy(artShared, artDownload, ART_BYTES);
    }
    snprintf(artSharedId, sizeof(artSharedId), "%s", artId);
    artOk = ok;
    artCount++;
    xSemaphoreGive(answerLock);
}

// the only place that writes the player result
static void storePlayer(bool ok, const char *reason)
{
    xSemaphoreTake(answerLock, portMAX_DELAY);
    playerOk = ok;
    snprintf(playerReason, sizeof(playerReason), "%s", reason);
    playerCount++;
    xSemaphoreGive(answerLock);
}

// the only place that writes the shared now playing. Failures get stored too (with ok false),
// so loop() always hears back and knows it can ask again
static void storeNowPlaying(const NowPlaying &n)
{
    xSemaphoreTake(answerLock, portMAX_DELAY);
    lastNowPlaying = n;
    nowPlayingCount++;
    xSemaphoreGive(answerLock);
}

static void sendQuestion(const char *text)
{
    if (!isOnline())
    {
        Serial.println("offline, can't ask");
        storeFallback("Brain offline", "I'm offline right now. No wifi connection", "sad");
        return;
    }
    if (!readyToSend())
    {
        // the first few seconds after Wi-Fi connects, before the clock is set
        Serial.println("clock not set yet, can't check the server's certificate");
        storeFallback("One sec", "Still waking up, ask me again in a few seconds.", "sleepy");
        return;
    }

    // let ArduinoJson build the body so quotes in the question get escaped
    JsonDocument req;
    req["text"] = text;
    String body;
    serializeJson(req, body);

    WiFiClientSecure client;
    HTTPClient http;
    secure(client);
    http.begin(client, String(SERVER_URL) + "/ask");
    http.addHeader("Content-Type", "application/json");
    http.addHeader("X-Steve-Key", STEVE_KEY);
    http.setTimeout(65000); // Render's free tier can take up to a minute to wake up

    unsigned long postStart = millis();
    int status = http.POST(body);
    unsigned long postTime = millis() - postStart;

    if (status == 401)
    {
        Serial.println("ask rejected: STEVE_KEY doesn't match the server");
        http.end();
        storeFallback("Wrong key", "My key doesn't fit the door.", "suspicious");
        return;
    }

    if (status != 200)
    {
        // negative = never got a response (Render down, no Wi-Fi, timed out)
        Serial.printf("ask failed, status %d after %lu ms\n", status, postTime);
        printTlsError(client);
        http.end();
        storeFallback("Brain offline", "I can't reach my brain right now.", "sad");
        return;
    }

    String resp = http.getString();
    http.end();
    Serial.printf("ask took %lu ms\n", postTime);

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, resp);
    if (err)
    {
        Serial.printf("ask reply parse failed: %s\n", err.c_str());
        storeFallback("Scrambled", "Hmm, my thoughts got scrambled. Try again?", "suspicious");
        return;
    }

    if (!doc["reply"].is<const char *>() || !doc["expression"].is<const char *>())
    {
        Serial.println("ask reply missing fields");
        storeFallback("Scrambled", "Hmm, my thoughts got scrambled. Try again?", "suspicious");
        return;
    }

    Answer a;
    snprintf(a.reply, sizeof(a.reply), "%s", (const char *)doc["reply"]);
    snprintf(a.expression, sizeof(a.expression), "%s", (const char *)doc["expression"]);
    // scene and data are optional, so fall back if the server didn't send them
    snprintf(a.headline, sizeof(a.headline), "%s", doc["headline"] | "");
    snprintf(a.scene, sizeof(a.scene), "%s", doc["scene"] | "none");
    a.tempC = doc["data"]["temp_c"] | NAN;
    a.highC = doc["data"]["high_c"] | NAN;
    a.lowC = doc["data"]["low_c"] | NAN;
    storeAnswer(a);
}

static void fetchNowPlaying()
{
    // = {} zeroes everything, so ok is false and every failure below can store n as it is
    NowPlaying n = {};

    if (!readyToSend())
    {
        storeNowPlaying(n); // quietly: it'd print every 5 seconds while Wi-Fi is down
        return;
    }

    WiFiClientSecure client;
    HTTPClient http;
    secure(client);
    http.begin(client, String(SERVER_URL) + "/now-playing");
    http.addHeader("X-Steve-Key", STEVE_KEY);
    // short: a poll that waits a minute is out of date by the time it answers.
    // If Render is asleep this one fails, and a later one finds it awake
    http.setTimeout(10000);

    unsigned long getStart = millis();
    int status = http.GET();
    unsigned long getTime = millis() - getStart;

    if (status != 200)
    {
        if (status == 401)
        {
            Serial.println("now playing rejected: STEVE_KEY doesn't match the server");
        }
        else
        {
            // 503 means Spotify needs logging in again (tools/spotify_login.py)
            Serial.printf("now playing failed, status %d after %lu ms\n", status, getTime);
            printTlsError(client);
        }
        http.end();
        storeNowPlaying(n);
        return;
    }

    String resp = http.getString();
    http.end();

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, resp);
    if (err)
    {
        Serial.printf("now playing parse failed: %s\n", err.c_str());
        storeNowPlaying(n);
        return;
    }

    // | gives a default when a field is missing, so an older server can't crash this
    n.playing = doc["playing"] | false;
    n.paused = doc["paused"] | false;
    snprintf(n.title, sizeof(n.title), "%s", doc["title"] | "");
    snprintf(n.artist, sizeof(n.artist), "%s", doc["artist"] | "");
    snprintf(n.artId, sizeof(n.artId), "%s", doc["art_id"] | "");
    n.progressMs = doc["progress_ms"] | 0UL;
    n.durationMs = doc["duration_ms"] | 0UL;
    n.bpm = doc["bpm"] | 0.0f;

    n.ok = true; // only now: everything above worked
    storeNowPlaying(n);
}

static void fetchArt(const char *artId)
{
    if (artDownload == nullptr || !readyToSend())
    {
        storeArt(artId, false);
        return;
    }

    WiFiClientSecure client;
    HTTPClient http;
    secure(client);
    http.begin(client, String(SERVER_URL) + "/art/" + artId + "?size=" + String(ART_SIZE));
    http.addHeader("X-Steve-Key", STEVE_KEY);
    http.setTimeout(10000);

    unsigned long getStart = millis();
    int status = http.GET();
    if (status != 200)
    {
        Serial.printf("album art failed, status %d\n", status);
        printTlsError(client);
        http.end();
        storeArt(artId, false);
        return;
    }

    // the server says how big the body is: it has to be exactly one square of pixels
    int size = http.getSize();
    if (size != (int)ART_BYTES)
    {
        Serial.printf("album art is %d bytes, expected %u\n", size, (unsigned)ART_BYTES);
        http.end();
        storeArt(artId, false);
        return;
    }

    // read the bytes straight into the pixel buffer. getString() would first copy all 28.8 KB
    // into a String in the chip's own RAM. The server sends them low byte first, the same
    // order the ESP32 keeps a uint16_t in, so no converting is needed
    auto *stream = http.getStreamPtr();
    uint8_t *into = (uint8_t *)artDownload;
    size_t got = 0;
    while (got < ART_BYTES && millis() - getStart < 15000)
    {
        // waits up to a second for more to arrive, returns 0 if nothing came
        size_t n = stream->readBytes(into + got, ART_BYTES - got);
        got += n;
        if (n == 0 && !http.connected())
        {
            break; // the connection closed before everything arrived
        }
    }
    http.end();

    bool ok = got == ART_BYTES;
    if (ok)
    {
        Serial.printf("album art took %lu ms\n", millis() - getStart);
    }
    else
    {
        Serial.printf("album art cut short: %u of %u bytes\n", (unsigned)got, (unsigned)ART_BYTES);
    }
    storeArt(artId, ok);
}

// pause, play or skip, through the server. Fire and forget: Spotify does it on its own time,
// and the next now playing check shows whether it happened
static void sendPlayer(const char *action)
{
    char reason[24] = "offline";
    bool ok = false;

    if (readyToSend())
    {
        WiFiClientSecure client;
        HTTPClient http;
        secure(client);
        http.begin(client, String(SERVER_URL) + "/player/" + action);
        http.addHeader("X-Steve-Key", STEVE_KEY);
        http.setTimeout(10000);

        int status = http.POST((uint8_t *)nullptr, 0); // a POST with no body: the action is in the address
        if (status == 200)
        {
            JsonDocument doc;
            if (deserializeJson(doc, http.getString()))
            {
                snprintf(reason, sizeof(reason), "bad reply");
            }
            else
            {
                ok = doc["ok"] | false;
                snprintf(reason, sizeof(reason), "%s", doc["reason"] | "");
            }
        }
        else
        {
            // 503 means Spotify needs logging in again, with the control permission this time
            snprintf(reason, sizeof(reason), "status %d", status);
            printTlsError(client);
        }
        http.end();
    }

    if (!ok)
    {
        Serial.printf("player %s didn't work: %s\n", action, reason);
    }
    storePlayer(ok, reason);
}

static void fetchBriefing()
{
    // static so its 2 KB isn't on this task's stack, which the TLS handshake needs most of.
    // Only this task fetches, so one copy is enough. It's zeroed every time so count starts
    // at 0 and every failure below can just store b as it is. memset rather than b = {},
    // which would build a zeroed 2 KB copy on the stack first
    static Briefing b;
    memset(&b, 0, sizeof(b));

    if (!readyToSend())
    {
        Serial.println("offline, can't fetch the briefing");
        storeBriefing(b);
        return;
    }

    WiFiClientSecure client;
    HTTPClient http;
    secure(client);
    http.begin(client, String(SERVER_URL) + "/briefing");
    http.addHeader("X-Steve-Key", STEVE_KEY);
    // fetched in the background before 9, so it can wait out a cold start. 65 s is about the
    // most setTimeout takes: it's a uint16_t, and anything over 65535 wraps around to a short wait
    http.setTimeout(65000);

    unsigned long getStart = millis();
    int status = http.GET();
    unsigned long getTime = millis() - getStart;

    if (status != 200)
    {
        if (status == 401)
        {
            Serial.println("briefing rejected: STEVE_KEY doesn't match the server");
        }
        else
        {
            Serial.printf("briefing failed, status %d after %lu ms\n", status, getTime);
            printTlsError(client);
        }
        http.end();
        storeBriefing(b);
        return;
    }

    String resp = http.getString();
    http.end();
    Serial.printf("briefing took %lu ms\n", getTime);

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, resp);
    if (err)
    {
        Serial.printf("briefing parse failed: %s\n", err.c_str());
        storeBriefing(b);
        return;
    }

    // a missing "cards" gives an empty array, so the loop just doesn't run
    for (JsonObject c : doc["cards"].as<JsonArray>())
    {
        // the server sends 7, but never write past the end of the array
        if (b.count == MAX_CARDS)
        {
            break;
        }

        const char *kind = c["kind"] | "";
        const char *title = c["title"] | "";

        // skip kinds this firmware doesn't know, so a newer server can't show junk
        bool panel = strcmp(kind, "panel") == 0;
        if (!panel && strcmp(kind, "face") != 0)
        {
            continue;
        }
        if (title[0] == '\0')
        {
            continue; // nothing to show
        }

        // fill the next free slot. If the card gets skipped below, count doesn't
        // move and the next card just overwrites this slot
        Card &card = b.cards[b.count];
        card.panel = panel;
        snprintf(card.id, sizeof(card.id), "%s", c["id"] | "");
        snprintf(card.scene, sizeof(card.scene), "%s", c["scene"] | "none");
        snprintf(card.expression, sizeof(card.expression), "%s", c["expression"] | "neutral");
        snprintf(card.title, sizeof(card.title), "%s", title);

        card.lineCount = 0;
        for (JsonVariant line : c["lines"].as<JsonArray>())
        {
            if (card.lineCount == MAX_CARD_LINES)
            {
                break;
            }
            const char *text = line | "";
            if (text[0] == '\0')
            {
                continue;
            }
            snprintf(card.lines[card.lineCount], sizeof(card.lines[0]), "%s", text);
            card.lineCount++;
        }

        snprintf(card.story, sizeof(card.story), "%s", c["story"] | "");

        // a panel with nothing under its title would just be an empty box
        if (card.panel && card.lineCount == 0 && card.story[0] == '\0')
        {
            continue;
        }

        b.count++;
    }

    Serial.printf("briefing has %d cards\n", b.count);
    storeBriefing(b);
}

// the only place that writes the shared game state. Failures get stored too (ok false),
// so loop() always hears back
static void storeGame(const GameState &g)
{
    xSemaphoreTake(answerLock, portMAX_DELAY);
    lastGame = g;
    gameCount++;
    xSemaphoreGive(answerLock);
}

static void fetchGame(const char *delay)
{
    // = {} zeroes everything: ok false, no games, so each failure below can store it as is
    GameState g = {};
    g.nextInS = -1;

    if (!readyToSend())
    {
        storeGame(g);
        return;
    }

    WiFiClientSecure client;
    HTTPClient http;
    secure(client);
    http.begin(client, String(SERVER_URL) + "/game?delay=" + delay);
    http.addHeader("X-Steve-Key", STEVE_KEY);
    http.setTimeout(10000); // like now playing: a slow answer is an old answer

    int status = http.GET();
    if (status != 200)
    {
        // 400 means the delay is outside what the server allows (0 to 300)
        Serial.printf("game check failed, status %d\n", status);
        printTlsError(client);
        http.end();
        storeGame(g);
        return;
    }

    String resp = http.getString();
    http.end();

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, resp);
    if (err)
    {
        Serial.printf("game parse failed: %s\n", err.c_str());
        storeGame(g);
        return;
    }

    for (JsonObject j : doc["games"].as<JsonArray>())
    {
        if (g.count >= MAX_GAMES)
        {
            break; // more teams on the server than room here, the first ones win
        }
        TeamGame &t = g.games[g.count]; // fill the slot in place, not a copy of it
        snprintf(t.id, sizeof(t.id), "%s", j["id"] | "");
        snprintf(t.league, sizeof(t.league), "%s", j["league"] | "");
        snprintf(t.us, sizeof(t.us), "%s", j["us"] | "");
        snprintf(t.them, sizeof(t.them), "%s", j["them"] | "");
        t.usColor = colorFromHex(j["us_color"] | "");
        t.themColor = colorFromHex(j["them_color"] | "");
        t.home = j["home"] | false;
        t.usScore = j["us_score"] | 0;
        t.themScore = j["them_score"] | 0;
        t.live = strcmp(j["state"] | "", "in") == 0; // the one place "in" is a string
        snprintf(t.detail, sizeof(t.detail), "%s", j["detail"] | "");
        g.count++;
    }
    g.nextInS = doc["next_in_s"] | -1L; // null while a game is on, and null means -1 here

    g.ok = true; // only now: everything above worked
    storeGame(g);
}

// "00205b" to the screen's 16-bit colour, 0 for anything that isn't six hex digits
static uint16_t colorFromHex(const char *hex)
{
    if (strlen(hex) != 6)
    {
        return 0;
    }
    char *end;
    unsigned long v = strtoul(hex, &end, 16);
    if (*end != '\0')
    {
        return 0;
    }
    uint16_t c = rgb565((v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF);
    return c == 0 ? 1 : c; // a real black team colour mustn't read as "none": 1 is too dark to tell apart
}

// the only place that writes the shared logo. Failures get stored too, so the game view hears back
static void storeLogo(const char *key, int size, bool ok)
{
    xSemaphoreTake(answerLock, portMAX_DELAY);
    if (ok)
    {
        memcpy(logoShared, logoDownload, size * size * sizeof(uint16_t));
    }
    snprintf(logoSharedKey, sizeof(logoSharedKey), "%s", key);
    logoSharedSize = size;
    logoOk = ok;
    logoCount++;
    xSemaphoreGive(answerLock);
}

// key is "nhl/TOR/24": the league, the team and the size, which is also how the game view
// tells its logos apart when they come back
static void fetchLogo(const char *key)
{
    char league[8], abbr[8];
    int size = 0;
    if (sscanf(key, "%7[^/]/%7[^/]/%d", league, abbr, &size) != 3 || size <= 0 || size > LOGO_BIG)
    {
        storeLogo(key, 0, false);
        return;
    }
    if (logoDownload == nullptr || !readyToSend())
    {
        storeLogo(key, size, false);
        return;
    }

    WiFiClientSecure client;
    HTTPClient http;
    secure(client);
    http.begin(client, String(SERVER_URL) + "/logo/" + league + "/" + abbr + "?size=" + String(size));
    http.addHeader("X-Steve-Key", STEVE_KEY);
    http.setTimeout(10000);

    unsigned long getStart = millis();
    int status = http.GET();
    size_t want = size * size * sizeof(uint16_t);
    if (status != 200 || http.getSize() != (int)want)
    {
        Serial.printf("logo %s failed, status %d\n", key, status);
        if (status < 0)
        {
            printTlsError(client);
        }
        http.end();
        storeLogo(key, size, false);
        return;
    }

    // straight into the buffer, like the album art
    auto *stream = http.getStreamPtr();
    uint8_t *into = (uint8_t *)logoDownload;
    size_t got = 0;
    while (got < want && millis() - getStart < 15000)
    {
        size_t n = stream->readBytes(into + got, want - got);
        got += n;
        if (n == 0 && !http.connected())
        {
            break;
        }
    }
    http.end();
    storeLogo(key, size, got == want);
}