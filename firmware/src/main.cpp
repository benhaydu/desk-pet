#include <Arduino.h>
#include <TFT_eSPI.h>
#include <esp_heap_caps.h>
#include "net.h"
#include "pins.h"
#include "eyes.h"
#include "console.h"
#include "ask.h"
#include "clocktime.h"
#include "headline.h"
#include "scene.h"
#include "touch.h"
#include "panel.h"
#include "player.h"
#include "reading.h"
#include "morning.h"
#include "sleep.h"
#include "timer.h"
#include "timerview.h"
#include "music.h"
#include "game.h"
#include "fonts.h"
#include "fonttest.h"
#include "palette.h"


const int FRAME_INTERVAL_MS = 33;
const int MOOD_HOLD_MS = 8000;           // a bit longer than the longest headline (7 s)
const unsigned long MIN_THINK_MS = 1200; // a fast answer still gets a moment of thinking first

const unsigned long PROMPT_TIMEOUT_MS = 30000; // give up on "how many minutes?" after this
const long MIN_TIMER_MINUTES = 1;
const long MAX_TIMER_MINUTES = 180;

const unsigned long NOW_PLAYING_POLL_MS = 5000; // how often to ask the server what's playing
const unsigned long AFTER_COMMAND_MS = 1000;    // after a pause, play or skip, check again this soon

// when to check /game again. Each answer decides the next wait, see gameWaitAfter
const unsigned long GAME_POLL_MS = 10000;                // a game is on: the server's cache is 10 s, faster gains nothing
const unsigned long GAME_RETRY_MS = 60000;               // a check failed and no game was on: Render waking up, Wi-Fi blinking
const unsigned long GAME_UNKNOWN_MS = 60 * 60 * 1000UL;  // no next game known: ESPN trouble on the server, or the off-season
const long GAME_RECHECK_LEAD_S = 60 * 60;                // check again this long before a start, in case the time moved
const unsigned long GAME_MAX_WAIT_MS = 24 * 60 * 60 * 1000UL; // longest wait ever: months in ms won't fit in 32 bits

const unsigned long HEAP_LOG_MS = 5 * 60 * 1000UL; // how often to log memory while we watch for fragmentation

// not static, the drawing modules (eyes, headline, scene, panel, reading, sleep, timerview, vine, music) use it through extern
TFT_eSPI tft = TFT_eSPI();
TFT_eSprite frame = TFT_eSprite(&tft);

unsigned long lastFrameTime = 0;

// /timing: a line a second about how the frames are doing, for measuring what a screen costs
static bool timingOn = false;


static Rect combine(Rect a, Rect b);
static long parseMinutes(const char *text);
static unsigned long gameWaitAfter(const GameState &g, bool gameWasOn);
static void logHeap();
static void recordFrame(unsigned long drawUs, unsigned long pushUs, unsigned long totalUs, unsigned long bytes);

void setup()
{
  Serial.begin(115200);
  touchInit();
  pinMode(PET_PIN_BUTTON, INPUT_PULLUP);

  tft.init();
  tft.setRotation(1);
  if (frame.createSprite(tft.width(), tft.height()) == nullptr)
  {
    Serial.println("Sprite allocation failed: not enough memory");
  }
  tft.fillScreen(pal::GROUND);
  sleepInit(); // after tft.init(), which switches the backlight on
  fontsInit(frame); // the smooth fonts, loaded once and kept, see fonts.h
  eyesInit();
  networkInit();
  askStart();
  musicInit();
  gameInit();

  Serial.println("heap,uptime_min,int_free,int_min,int_big,ps_free,ps_min,ps_big");
  logHeap();
}

void loop()
{
  static unsigned long moodSetAt = 0;
  static bool holdingMood = false;
  static bool asking = false;        // a question is out, until its answer is on screen
  static bool briefWanted = false;   // /brief: play the next briefing that arrives
  static bool wantThinking = false;  // start thinking as soon as his face is free
  static bool answerWaiting = false; // an answer arrived, show it once he's thought for a moment
  static unsigned long thinkingSince = 0;
  static bool askingMinutes = false; // waiting for the number after /timer or /focus
  static TimerKind askingFor = TimerKind::Plain;
  static unsigned long askedAt = 0;

  // checking /game. Unlike now playing there's no fixed interval: each answer decides when
  // the next check is, see gameWaitAfter. Up here so the /game command can reach them
  static bool gameWaiting = false;       // a check is out and hasn't come back yet
  static unsigned long gameWaitFrom = 0; // when the last answer arrived, the wait counts from here
  static unsigned long gameWaitMs = 0;   // how long after that to check again. 0 at boot: straight away
  static bool gameOn = false;            // the last answer that worked had a game in it
  static bool gameExpected = false;      // the next check is for a known game, so it may run in the dark
  static unsigned long seenGame = 0;

  // nothing to draw while the screen is dark, so the chip gets to rest too
  if (!sleepScreenDark() && millis() - lastFrameTime >= FRAME_INTERVAL_MS)
  {
    lastFrameTime = millis();

    unsigned long frameStart = micros();

    updateEyes();
    updateScene();
    updateReading();
    updateMusic(); // before the timer view, so when a timer starts the music steps aside first
    updateTimerView();
    updateGame();

    // the face's box, grown to cover the scene while one is showing
    Rect r = faceRegion();
    if (sceneActive())
    {
      r = combine(r, sceneRegion());
    }

    // and the newspaper, where it is now and where it was last frame
    Rect paper = readingRegion();
    if (readingActive() && paper.w > 0)
    {
      r = combine(r, paper);
    }

    // and the timer's ring or vine. Once Steve has settled into its layout, its own region
    // covers him, and it's smaller than his full-size box, so it replaces that
    Rect timerBox = timerViewRegion();
    if (timerViewOwnsFace())
    {
      r = timerBox;
    }
    else if (timerViewActive() && timerBox.w > 0)
    {
      r = combine(r, timerBox);
    }

    // and the Now Playing screen, the same way. It can't take over while the timer is up
    Rect musicBox = musicRegion();
    if (musicOwnsFace() && !timerViewActive())
    {
      r = musicBox;
    }
    else if (musicActive())
    {
      r = combine(r, musicBox);
    }

    // a scene, paper, ring or song that just went away still has its last frame on screen, wipe it once
    Rect leftover;
    if (sceneTakeClear(leftover))
    {
      r = combine(r, leftover);
    }
    if (readingTakeClear(leftover))
    {
      r = combine(r, leftover);
    }
    if (timerViewTakeClear(leftover))
    {
      r = combine(r, leftover);
    }
    if (musicTakeClear(leftover))
    {
      r = combine(r, leftover);
    }
    if (gameTakeClear(leftover))
    {
      r = combine(r, leftover);
    }
    if (fontTestTakeClear(leftover))
    {
      r = combine(r, leftover);
    }

    // a goal, a win, the focus summary or the /fonts page covers everything, so the whole screen goes out
    if (gameOwnsScreen() || fontTestActive())
    {
      r = {0, 0, 320, 240};
    }

    // right after a mode switch the old face is still on screen, so wipe everything once
    if (faceTakeFullRedraw())
    {
      r = {0, 0, 320, 240};
    }

    frame.fillRect(r.x, r.y, r.w, r.h, pal::GROUND);
    drawSceneBack(); // behind Steve
    if (!sleepCoversFace())
    {
      drawFace(); // no point drawing open eyes that the closed ones would hide
    }
    drawMusic(r);     // headphones on him, and any part of the song card that changed
    drawTimerView(r); // the ring around him or the vine beside him
    drawReading();    // the paper he's holding, in front of his eyes
    drawSleep();      // closed eyes and z's at night
    drawSceneFront(); // in front of Steve
    drawGame(r);      // the score ticker along the bottom, or a celebration over everything
    drawFontTest();   // test only: the /fonts page, over even that

    unsigned long drawDone = micros();

    // only push the part of the screen that's in use
    frame.pushSprite(r.x, r.y, r.x, r.y, r.w, r.h);
    unsigned long pixels = (unsigned long)r.w * r.h;

    // a part of the song card that changed outside that box (the progress bar, mostly).
    // A second small push is much cheaper than one box stretched to cover both
    Rect extra;
    if (musicTakeExtra(extra))
    {
      frame.pushSprite(extra.x, extra.y, extra.x, extra.y, extra.w, extra.h);
      pixels += (unsigned long)extra.w * extra.h;
    }
    if (gameTakeExtra(extra))
    {
      frame.pushSprite(extra.x, extra.y, extra.x, extra.y, extra.w, extra.h);
      pixels += (unsigned long)extra.w * extra.h;
    }
    unsigned long pushDone = micros();

    // after the face push, so a full-screen clear can never wipe fresh text
    updateHeadline();
    drawHeadline(r);
    updatePanel();
    drawPanel();

    if (timingOn)
    {
      // the headline and the briefing draw and push themselves after the main push, so they
      // only show up in the total
      recordFrame(drawDone - frameStart, pushDone - drawDone, micros() - frameStart, pixels * 2);
    }
  }

  updateNetwork();
  updateTouch();
  updatePlayer();
  updateTimer();

  // a countdown just ran out: the view shows its ending
  if (timerTakeFinished())
  {
    Serial.printf("time's up (%s)\n", timerKind() == TimerKind::Focus ? "focus" : "timer");
    timerViewFinished(timerKind());
  }

  // nobody answered "how many minutes?", so drop it. This has to be out here, not in the
  // readLine block: that block only runs when something is typed
  if (askingMinutes && millis() - askedAt >= PROMPT_TIMEOUT_MS)
  {
    askingMinutes = false;
    Serial.println("never mind, no timer");
  }

  // answering a question or playing the briefing: his whole face is in use
  bool answering = asking || holdingMood || headlineActive() || sceneActive() || playerActive();

  // busy with that or a timer: the morning keeps the paper down, and at night he stays up
  // (or wakes up) for it
  bool steveBusy = answering || timerViewBusy() || gameBusy();
  updateMorning(steveBusy);
  updateSleep(steveBusy);

  // the timer steps aside whenever Steve needs his whole face, and comes back after.
  // Not for the timer itself, or it would hide itself
  timerViewSetAside(answering || readingActive() || !sleepFaceFree());
  musicSetAside(answering || readingActive() || !sleepFaceFree());
  gameSetAside(answering || readingActive() , !sleepFaceFree());

  // at night his face is busy waking up first, so the thinking waits for it
  if (wantThinking && sleepFaceFree())
  {
    wantThinking = false;
    setExpression(THINKING);
    setThinking(true);
    thinkingSince = millis();
  }

  // a tap: wakes him a little at night, cuts a celebration short, puts away a timer's ending (or starts the break),
  // pauses, plays or skips the music, skips a card during the briefing, or starts the briefing
  // while he's reading the paper.
  // && stops at the first false, so each one only runs if the ones before didn't use the tap
  if (touchTakePress() && !sleepTap() && !gameTap() && !timerViewTap() && !musicTap())
  {
    if (playerActive())
    {
      playerSkip();
    }
    else if (!morningTap())
    {
      Serial.println("tap");
    }
  }

  // typed lines: /commands for testing, anything else goes to Steve
  char question[128];
  if (readLine(question, sizeof(question)))
  {
    if (askingMinutes)
    {
      // while asking, the line is the answer: not a command and not a question for Steve
      long minutes = parseMinutes(question);
      if (strcmp(question, "cancel") == 0)
      {
        askingMinutes = false;
        Serial.println("ok, no timer");
      }
      else if (minutes < 0)
      {
        askedAt = millis(); // they're answering, so give them another 30 s
        Serial.println("Please enter a whole number from 1 to 180");
      }
      else
      {
        askingMinutes = false;
        timerStart(askingFor, minutes);
        Serial.printf("%s: %ld min\n", askingFor == TimerKind::Focus ? "focus" : "timer", minutes);
      }
    }
    else if (strcmp(question, "/mini") == 0)
    {
      setFaceMode(FACE_MINI);
    }
    else if (strcmp(question, "/full") == 0)
    {
      setFaceMode(FACE_FULL);
    }
    else if (strcmp(question, "/heap") == 0)
    {
      logHeap();
    }
    else if (strcmp(question, "/timing") == 0)
    {
      // test only: a line a second about the frames, /timing again stops it
      timingOn = !timingOn;
      setup_t s; tft.getSetup(s);
      Serial.printf("spi %d MHz\n", s.tft_spi_freq / 10);
      Serial.println(timingOn ? "timing on: fps, average draw and push, slowest frame, data pushed" : "timing off");
    }
    else if (strcmp(question, "/fonts") == 0)
    {
      // test only: the new fonts and colours on the real panel, plus what they cost to draw
      fontTestToggle();
    }
    else if (strcmp(question, "/game") == 0)
    {
      gameWaitMs = 0; // check now, through the normal path below
    }
    else if (strncmp(question, "/delay", 6) == 0 && (question[6] == '\0' || question[6] == ' '))
    {
      // "/delay" says what it is, "/delay 60" changes it. Saved, so it's still set after a reboot
      char *end = nullptr;
      long s = question[6] == ' ' ? strtol(question + 7, &end, 10) : -1;
      if (question[6] == ' ' && (end == question + 7 || *end != '\0' || s < 0 || s > 300))
      {
        Serial.println("Please enter a whole number of seconds from 0 to 300");
      }
      else
      {
        if (question[6] == ' ')
        {
          gameSetDelay(s);
          gameWaitMs = 0; // check again now, with the new delay
        }
        Serial.printf("scores are held back %d s\n", gameDelay());
      }
    }
    else if (strncmp(question, "/preview ", 9) == 0)
    {
      // test only: /preview goal, td, fg, win, saintswin, summary or ticker
      if (!gamePreview(question + 9))
      {
        Serial.println("try goal, td, fg, win, saintswin, summary or ticker");
      }
    }
    else if (strcmp(question, "/gametest") == 0)
    {
      gameSelfTest();
    }
    else if (strcmp(question, "/waits") == 0)
    {
      // test only: gameWaitAfter's ten cases, worth running again after changing it
      GameState g = {};
      g.ok = true;
      g.count = 1;
      Serial.printf("1: %lu (want 10000)\n", gameWaitAfter(g, false));

      g = {};
      g.ok = true;
      g.nextInS = 251349;
      Serial.printf("2: %lu (want 86400000)\n", gameWaitAfter(g, false));

      g.nextInS = 1800;
      Serial.printf("3: %lu (want 1800000)\n", gameWaitAfter(g, false));

      g.nextInS = 0;
      Serial.printf("4: %lu (want 10000)\n", gameWaitAfter(g, false));

      g.nextInS = 5;
      Serial.printf("5: %lu (want 10000)\n", gameWaitAfter(g, false));

      g.nextInS = -1;
      Serial.printf("6: %lu (want 3600000)\n", gameWaitAfter(g, false));

      g = {}; // ok is false: a failed check
      Serial.printf("7: %lu (want 10000)\n", gameWaitAfter(g, true));
      Serial.printf("8: %lu (want 60000)\n", gameWaitAfter(g, false));

      g.ok = true;
      g.nextInS = 7776000;
      Serial.printf("9: %lu (want 86400000)\n", gameWaitAfter(g, false));

      g.nextInS = 3600;
      Serial.printf("10: %lu (want 3600000)\n", gameWaitAfter(g, false));
    }
    else if (strcmp(question, "/touch") == 0)
    {
      // test only: print the touch wire's readings, /touch again stops it
      static bool touchPrinting = false;
      touchPrinting = !touchPrinting;
      touchDebug(touchPrinting);
    }
    else if (strcmp(question, "/pause") == 0 || strcmp(question, "/play") == 0 || strcmp(question, "/next") == 0)
    {
      // the same as tapping while the music is up, but works any time
      musicControl(question + 1);
    }
    else if (strcmp(question, "/head") == 0)
    {
      headlineShow("Hey Ben!");
    }
    else if (strcmp(question, "/headlong") == 0)
    {
      headlineShow("Locks stop two threads at once");
    }
    else if (strcmp(question, "/time") == 0)
    {
      // the board's own clock, to compare with the server's
      struct tm now;
      if (localNow(now))
      {
        char buf[32];
        strftime(buf, sizeof(buf), "%a %I:%M %p", &now);
        Serial.println(buf);
      }
      else
      {
        Serial.println("clock not set yet");
      }
    }
    else if (strcmp(question, "/brief") == 0)
    {
      // test only: fetch a fresh briefing and play it when it arrives
      if (briefingRequest())
      {
        briefWanted = true;
      }
      else
      {
        Serial.println("Steve's busy, try again in a sec");
      }
    }
    else if (strcmp(question, "/replay") == 0)
    {
      // test only: replay the last briefing without asking the server again
      static Briefing b;
      briefingLatest(b);
      if (b.count == 0)
      {
        Serial.println("no briefing yet, try /brief first");
      }
      else
      {
        holdingMood = false;
        playerStart(b);
      }
    }
    else if (strcmp(question, "/read") == 0)
    {
      // test only: the reading look on its own, /read again puts the paper down
      if (readingActive())
      {
        readingHide();
      }
      else
      {
        readingShow();
      }
    }
    else if (strcmp(question, "/morning") == 0)
    {
      // test only: the whole weekday morning right now, fetch, paper, tap, briefing.
      // It counts as today's, so the real one won't run again today
      morningForce();
    }
    else if (strcmp(question, "/sleep") == 0)
    {
      // test only: act like it's night, /auto goes back to the clock
      sleepForce(1);
    }
    else if (strcmp(question, "/wake") == 0)
    {
      // test only: act like it's daytime
      sleepForce(0);
    }
    else if (strcmp(question, "/auto") == 0)
    {
      sleepForce(-1);
    }
    else if (strcmp(question, "/yawn") == 0)
    {
      sleepYawn();
    }
    else if (strcmp(question, "/timer") == 0 || strcmp(question, "/focus") == 0)
    {
      askingFor = strcmp(question, "/focus") == 0 ? TimerKind::Focus : TimerKind::Plain;
      askingMinutes = true;
      askedAt = millis();
      if (askingFor == TimerKind::Focus)
      {
        Serial.println("How many minutes of focus? (1-180, or cancel)");
      }
      else
      {
        Serial.println("How many minutes? (1-180, or cancel)");
      }
    }
    else if (strcmp(question, "/cancel") == 0)
    {
      if (timerRunning())
      {
        timerCancel();
        Serial.println("cancelled");
      }
      else if (timerViewDismiss())
      {
        Serial.println("put away"); // "Time's up!" or the flowers, with nothing counting
      }
      else
      {
        Serial.println("no timer");
      }
    }
    else if (strcmp(question, "/left") == 0)
    {
      if (timerRunning())
      {
        // round up, so it shows 0:01 in the last second rather than 0:00 while still running
        unsigned long s = (timerRemainingMs() + 999) / 1000;
        Serial.printf("%lu:%02lu left\n", s / 60, s % 60);
      }
      else
      {
        Serial.println("no timer");
      }
    }
    else if (question[0] == '/')
    {
      // anything else starting with / is a scene test: /rain, /sun, /storm...
      // question + 1 skips the slash, an unknown name just hides the scene
      sceneShow(question + 1);
    }
    else if (!askSubmit(question))
    {
      Serial.println("Steve's busy, try again in a sec");
    }
    else
    {
      // a new question wraps up the briefing and clears the old answer
      playerStop();
      headlineHide();
      sceneHide();
      holdingMood = false;
      asking = true;
      answerWaiting = false;
      wantThinking = true; // the face reacts once it's free (the wantThinking block)
    }
  }

  // a new answer arrived: note it, it's shown below once he's ready
  static unsigned long seenVersion = 0;
  if (askVersion() != seenVersion)
  {
    seenVersion = askVersion();
    answerWaiting = true;
  }

  // react with the face, show the scene, label it with the headline. Only once he's been
  // thinking for a moment, so a fast answer (or one that arrives while he's still waking up)
  // doesn't flash past
  if (answerWaiting && !wantThinking && millis() - thinkingSince >= MIN_THINK_MS)
  {
    answerWaiting = false;
    Answer a;
    askLatest(a);

    asking = false;
    setThinking(false);
    setExpression(expressionFromName(a.expression));
    sceneShow(a.scene);

    // an empty headline (an older server) just means no text, the face still answers
    if (a.headline[0] != '\0')
    {
      headlineShow(a.headline);
    }

    moodSetAt = millis();
    holdingMood = true;

    Serial.printf("Steve (%s): %s\n", a.expression, a.reply);
    Serial.printf("  headline: %s  scene: %s  temp: %.1f\n", a.headline, a.scene, a.tempC);
  }

  // a new briefing arrived: always print it, but only play it here for /brief.
  // The morning watches for its own fetches and plays them itself
  static unsigned long seenBriefing = 0;
  if (briefingVersion() != seenBriefing)
  {
    seenBriefing = briefingVersion();
    static Briefing b;
    briefingLatest(b);

    if (b.count == 0)
    {
      Serial.println("briefing came back empty, see the error above");
    }
    for (int i = 0; i < b.count; i++)
    {
      const Card &c = b.cards[i];
      Serial.printf("card %d: %s %s  scene=%s  expr=%s  \"%s\"\n",
                    i, c.id, c.panel ? "panel" : "face", c.scene, c.expression, c.title);
      for (int j = 0; j < c.lineCount; j++)
      {
        Serial.printf("    %s\n", c.lines[j]);
      }

      if (c.story[0] != '\0')
      {
        Serial.printf("    story: %s\n", c.story);
      }
    }

    if (briefWanted)
    {
      briefWanted = false;
      holdingMood = false;
      playerStart(b); // does nothing if it's empty
    }
  }

  // ask the server what's playing every 5 s and hand it to the Now Playing screen. Only one
  // check at a time, so a slow server can't fill the queue and block questions. Not while the
  // screen is dark: nobody would see it, and the server gets to sleep too
  static bool nowPlayingWaiting = false;
  static unsigned long nowPlayingAskedAt = 0;
  static unsigned long seenNowPlaying = 0;
  static bool skipStale = false; // the check that's out was asked before a tap, so it's out of date

  // a pause, play or skip was just sent: check again soon instead of in up to 5 s. A check
  // already on its way was asked before the command, and would undo what the screen shows
  if (musicTakeRefresh())
  {
    skipStale = nowPlayingWaiting;
    nowPlayingAskedAt = millis() - NOW_PLAYING_POLL_MS + AFTER_COMMAND_MS;
  }

  if (nowPlayingVersion() != seenNowPlaying)
  {
    seenNowPlaying = nowPlayingVersion();
    nowPlayingWaiting = false;
    NowPlaying n;
    nowPlayingLatest(n);
    if (skipStale)
    {
      skipStale = false;
      n.ok = false; // musicResult ignores it, the check after the command is the one that counts
    }
    musicResult(n);

    // print only when the song changes, not every 5 s
    static char lastPrinted[64] = "";
    if (n.ok && n.playing && strcmp(n.title, lastPrinted) != 0)
    {
      snprintf(lastPrinted, sizeof(lastPrinted), "%s", n.title);
      if (n.bpm > 0)
      {
        Serial.printf("now playing: %s - %s (%.0f bpm)\n", n.title, n.artist, n.bpm);
      }
      else
      {
        Serial.printf("now playing: %s - %s (tempo unknown, no nodding)\n", n.title, n.artist);
      }
    }
  }
  if (!nowPlayingWaiting && !sleepScreenDark() && millis() - nowPlayingAskedAt >= NOW_PLAYING_POLL_MS &&
      nowPlayingRequest())
  {
    nowPlayingWaiting = true;
    nowPlayingAskedAt = millis();
  }

  // a pause, play or skip came back. Only a failure needs anything doing
  static unsigned long seenPlayer = 0;
  if (playerVersion() != seenPlayer)
  {
    seenPlayer = playerVersion();
    musicPlayerResult();
  }

  // an album cover finished downloading
  static unsigned long seenArt = 0;
  if (artVersion() != seenArt)
  {
    seenArt = artVersion();
    musicArtReady();
  }

  // a /game answer came back: decide when to check next (the variables are at the top of loop)
  if (gameVersion() != seenGame)
  {
    seenGame = gameVersion();
    gameWaiting = false; // it's back, so another check may go out

    GameState g;
    gameLatest(g);

    // the old gameOn on purpose: a failed check mid-game retries fast
    gameWaitMs = gameWaitAfter(g, gameOn);
    gameWaitFrom = millis();

    // a failed check says nothing about whether the game ended, so only a good answer
    // changes what we believe. Otherwise one blip mid-game could stop the checks till morning
    if (g.ok)
    {
      gameOn = g.count > 0;
      gameExpected = gameOn || g.nextInS >= 0;
    }
    gameResult(g); // goals, the ticker and the celebrations. It prints what happened itself

    // during a game this comes every 10 s, so only the quiet times get a line
    if (!g.ok)
    {
      Serial.println("game: check failed");
    }
    else if (g.count == 0)
    {
      Serial.printf("game: nothing on, next in %ld s, next check in %lu s%s\n", g.nextInS, gameWaitMs / 1000,
                    gameExpected ? " (expected)" : "");
    }
  }

  // send a check when the last answer's wait is up. In the dark only for a known game,
  // otherwise a retry loop at 2 am would keep waking Render for nobody
  if (!gameWaiting && millis() - gameWaitFrom >= gameWaitMs && isOnline() &&
      (!sleepScreenDark() || gameExpected) && gameRequest(gameDelay()))
  {
    gameWaiting = true;
  }

  // relax back to neutral once, after the hold runs out. The briefing sets its own faces
  if (holdingMood && !playerActive() && millis() - moodSetAt > MOOD_HOLD_MS)
  {
    setExpression(NEUTRAL);
    holdingMood = false;
  }

  // keeps going at night on purpose: polling stops then, so it shows what the heap does without it
  static unsigned long heapLoggedAt = 0;
  if (millis() - heapLoggedAt >= HEAP_LOG_MS)
  {
    heapLoggedAt = millis();
    logHeap();
  }

  // dark screen, nothing to animate: let the chip idle between passes instead of spinning.
  // 10 ms is still twice as often as the touch pad is read, so taps aren't missed
  if (sleepScreenDark())
  {
    delay(10);
  }
}

// the smallest box that covers both a and b
static Rect combine(Rect a, Rect b)
{
  int left = min(a.x, b.x);
  int top = min(a.y, b.y);
  int right = max(a.x + a.w, b.x + b.w);
  int bottom = max(a.y + a.h, b.y + b.h);
  return {left, top, right - left, bottom - top};
}

// the whole line as a number of minutes, or -1 if it isn't one.
// "10abc", "abc", "", "0" and "500" are all -1
static long parseMinutes(const char *text)
{
  char *end;
  long n = strtol(text, &end, 10);
  // end == text: no digits at all. *end != '\0': something after the digits
  if (end == text || *end != '\0' || n < MIN_TIMER_MINUTES || n > MAX_TIMER_MINUTES)
  {
    return -1;
  }
  return n;
}

static unsigned long gameWaitAfter(const GameState &g, bool gameWasOn)
{
  if (!g.ok)
  {
    // mid-game a failed check is worth retrying fast, otherwise give Render a minute
    return gameWasOn ? GAME_POLL_MS : GAME_RETRY_MS;
  }
  if (g.count > 0)
  {
    return GAME_POLL_MS;
  }
  if (g.nextInS < 0)
  {
    return GAME_UNKNOWN_MS;
  }

  // a game's coming: work in seconds, where it can't overflow, and convert once at the end
  long waitS;
  if (g.nextInS > GAME_RECHECK_LEAD_S)
  {
    waitS = g.nextInS - GAME_RECHECK_LEAD_S; // check again an hour before, in case it moved
  }
  else
  {
    waitS = g.nextInS; // within the hour: at the start
  }

  const long minS = GAME_POLL_MS / 1000;     // 0 means "any moment", which still isn't a busy loop
  const long maxS = GAME_MAX_WAIT_MS / 1000; // months away won't fit in 32-bit milliseconds
  if (waitS < minS)
  {
    waitS = minS;
  }
  if (waitS > maxS)
  {
    waitS = maxS;
  }
  return (unsigned long)waitS * 1000UL;
}

// one CSV line of memory numbers, for both pools. "min" is the lowest free has been since boot,
// "big" is the largest single free piece. A connection needs a big piece, not just lots of free
static void logHeap()
{
  Serial.printf("heap,%lu,%u,%u,%u,%u,%u,%u\n",
                millis() / 60000,
                heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM),
                heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
}

// adds one frame to this second's numbers, and prints them once the second's up.
// The average says what a screen usually costs, the slowest frame is where a stutter shows
static void recordFrame(unsigned long drawUs, unsigned long pushUs, unsigned long totalUs, unsigned long bytes)
{
  static unsigned long since = 0;
  static unsigned long frames = 0, drawSum = 0, pushSum = 0, worst = 0, byteSum = 0;
  frames++;
  drawSum += drawUs;
  pushSum += pushUs;
  byteSum += bytes;
  worst = max(worst, totalUs);

  unsigned long now = millis();
  if (now - since < 1000)
  {
    return;
  }
  float seconds = (now - since) / 1000.0f;
  if (since != 0) // the first one only marks the start
  {
    Serial.printf("fps %.0f  draw %.1f ms  push %.1f ms  slowest %.1f ms  pushed %lu KB/s\n",
                  frames / seconds, drawSum / 1000.0f / frames, pushSum / 1000.0f / frames,
                  worst / 1000.0f, (unsigned long)(byteSum / 1024 / seconds));
  }
  since = now;
  frames = drawSum = pushSum = worst = byteSum = 0;
}