#pragma once
#include "ask.h"  // GameState
#include "eyes.h" // Rect

// our teams' games on screen. Each /game answer is compared with the last one to spot goals,
// a ticker slides up along the bottom while a game is on, and a goal, touchdown, field goal or
// win takes over the screen for a few seconds. During a focus timer it all stays quiet, and a
// summary of what was missed shows once the focus is over

void gameInit();                     // once in setup(): logo memory and the saved delay
void gameResult(const GameState &g); // a /game answer came back. Failed ones are ignored
void updateGame();                   // once per frame, before working out the push region
void drawGame(Rect pushed);          // once per frame, last thing before the push
bool gameOwnsScreen();               // a celebration or the summary is up: push the whole screen
bool gameTakeExtra(Rect &out);       // after the main push: the ticker, if it changed outside that region
bool gameTakeClear(Rect &out);       // true once after a celebration ends, with the area to wipe
// aside: Steve needs his face and the bottom band (answers, the briefing, the paper), so the
// ticker hides and celebrations wait. asleep: he's asleep or waking up, so celebrations wait,
// but the ticker keeps crawling under his closed eyes
void gameSetAside(bool aside, bool asleep);
bool gameTickerUp();                 // the ticker is using the bottom band, so the music hides its progress bar
bool gameBusy();                     // a game is live or a celebration is waiting, so he stays up for it
bool gameTap();                      // a tap. True if it ended a celebration or the summary early

int gameDelay();                     // seconds /game holds scores back, to match the stream
void gameSetDelay(int seconds);      // /delay: saved, so it survives a reboot

bool gamePreview(const char *what);  // test only: goal, td, fg, win, saintswin, summary or ticker
void gameSelfTest();                 // test only: the scoring rules and two made-up games, for /gametest