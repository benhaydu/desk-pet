#pragma once
#include <stddef.h>
#include <stdint.h>

// talks to Steve's server on a background task, so loop() never waits on the network

struct Answer
{
    char reply[256];
    char expression[16];
    char headline[56]; // the server's HEADLINE_MAX is 55
    char scene[16];
    float tempC;
    float highC;
    float lowC;
};

constexpr int MAX_CARDS = 8;
constexpr int MAX_CARD_LINES = 2;

struct Card
{
    char id[16];
    bool panel;          // false = face card (headline + scene), true = panel (title, facts, story)
    char scene[16];
    char expression[16];
    char title[56];      // a face card's title is its headline, up to 55
    char lines[MAX_CARD_LINES][28]; // short facts, up to 26
    int lineCount;
    char story[92];      // one sentence the panel wraps, up to 90, empty if there isn't one
};

struct Briefing
{
    Card cards[MAX_CARDS];
    int count;           // 0 means the fetch failed
};

// what's playing on Spotify, from the server's /now-playing
struct NowPlaying
{
    bool ok;                  // false = the check failed, which isn't the same as "nothing playing"
    bool playing;
    bool paused;              // a song is up but paused, so a tap can start it again
    char title[64];           // the server caps these at 60 characters
    char artist[64];
    unsigned long progressMs; // how far into the song, when the server answered
    unsigned long durationMs;
    char artId[32];           // Spotify ids are 22 characters. Changes when the album does
    float bpm;                // the song's tempo, 0 if nobody knows it
};

constexpr int MAX_GAMES = 2; // one per team the server follows

// one of our teams' games, from our side, from the server's /game
struct TeamGame
{
    char id[12];     // "leafs" or "saints", picks colours and icons
    char league[8];  // "nhl" or "nfl", how a jump in the score is read
    char us[8];      // "TOR"
    char them[8];
    uint16_t usColor;   // ESPN's team colours, ready for the screen. 0 if it didn't send one
    uint16_t themColor;
    bool home;
    int usScore;
    int themScore;
    bool live;       // true while it's being played, false for a game that just finished
    char detail[24]; // ESPN's short status: "12:41 - 2nd", "Final/OT"
};

struct GameState
{
    bool ok;                   // false = the check failed, which isn't the same as "no game"
    TeamGame games[MAX_GAMES];
    int count;
    long nextInS;              // nothing on: seconds until the next game. -1 if unknown
};

void askStart();

// questions
bool askSubmit(const char *question);
unsigned long askVersion();
void askLatest(Answer &out);

// the morning briefing
bool briefingRequest();
unsigned long briefingVersion();
void briefingLatest(Briefing &out);

// what's playing. Ask, wait for the version to change, then read it
bool nowPlayingRequest();
unsigned long nowPlayingVersion();
void nowPlayingLatest(NowPlaying &out);

// our teams' games, from the server's /game. delayS holds the answer back that many
// seconds, so a goal shows when the stream shows it
bool gameRequest(int delayS);
unsigned long gameVersion();
void gameLatest(GameState &out);

// controlling Spotify: "play", "pause" or "next". Fire and forget, the next now playing
// check shows the result
bool playerRequest(const char *action);
unsigned long playerVersion();                    // goes up when a command has been sent, worked or not
bool playerLatest(char *reason, size_t reasonSize); // true if it worked. reason: "no_device", "refused", ...

// album covers from the server's /art: square, raw RGB565, the same kind of values as the team icons
constexpr int ART_SIZE = 120;
constexpr size_t ART_BYTES = ART_SIZE * ART_SIZE * sizeof(uint16_t);

bool artRequest(const char *artId); // download this album's cover in the background
unsigned long artVersion();         // goes up when a download finishes, even a failed one
// copies the last download out: its album id, and the pixels if it worked (pixels must hold
// ART_SIZE * ART_SIZE). False if that download failed
bool artLatest(char *artId, size_t idSize, uint16_t *pixels);

// team logos from the server's /logo: square, raw RGB565 on a light disc that the board cuts
// round. A small one for the ticker and a big one for the scoreboard
constexpr int LOGO_SMALL = 24;
constexpr int LOGO_BIG = 64;
constexpr size_t LOGO_MAX_BYTES = LOGO_BIG * LOGO_BIG * sizeof(uint16_t);

bool logoRequest(const char *league, const char *abbr, int size); // download it in the background
unsigned long logoVersion();                                     // goes up when a download finishes, even a failed one
// copies the last download out: which logo it was ("nhl/TOR/24"), and its pixels if it worked
// and is the size asked for. pixels must hold size * size. False if it failed or isn't that size
bool logoLatest(char *key, size_t keySize, uint16_t *pixels, int size);