import time
import threading
from datetime import datetime, timedelta, timezone
from zoneinfo import ZoneInfo
from collections import deque

import httpx

# Should the briefing show a game that's almost a week away? Yes: the Saints only play
# once a week, so "next game Sunday" is still the useful thing to know. The label always
# includes the day and date, so it's never confused with tonight, and Claude decides how
# to phrase it.

RECENT = timedelta(days=3)  # how far back a game still counts as "last night"
LOCAL = ZoneInfo("America/Vancouver") # dates shown to Claude are in My time, not UTC
FINAL_KEEP_S = 15 * 60  # how long a finished game stays up before the strip goes away
MAX_GAME_LENGTH = timedelta(hours=5)  # a finished game that started earlier than this ended long ago
SCOREBOARD_CACHE_S = 10  # ESPN only updates every few seconds, so this costs nothing in freshness
SCHEDULE_CACHE_S = 60 * 60  # schedules barely change, an hour old is fine
PUCK_DROP_GRACE = timedelta(minutes=30)  # games start a few minutes after the listed time
MAX_DELAY_S = 300  # the longest delay /game accepts, and so how much history is kept


# (time.monotonic(), what /game would have said at that moment), oldest first.
# Newest goes on the right, old ones come off the left
_history: deque[tuple[float, dict]] = deque()

# the board and /docs can ask at the same moment, and FastAPI answers each on its own
# thread. One at a time through the history, or one could read it while another adds
_history_lock = threading.Lock()

# the teams the briefing follows, one more line here to follow another
TEAMS = {
    "leafs": {"sport": "hockey", "league": "nhl", "team": "tor"},
    "saints": {"sport": "football", "league": "nfl", "team": "no"},
}

# ESPN says a game is over but not when it ended, so remember when we first saw it over.
# Event id -> time.monotonic(). It gains one entry per finished game, a hundred or so a
# season, and a server restart empties it anyway, so it never needs cleaning up
_final_seen: dict[str, float] = {}

# url -> (time.monotonic() when fetched, the response). Keyed by url, so each league's
# scoreboard and each team's schedule has its own entry
_responses: dict[str, tuple[float, dict]] = {}

# (league, abbreviation) -> the logo ESPN links to for that team. Filled from the scoreboard,
# so /logo only ever downloads an address ESPN itself gave us, never one a request made up
_logo_urls: dict[tuple[str, str], str] = {}


def _fetch_json(url: str) -> dict | None:
    # one ESPN request as a dict, None if anything goes wrong
    try:
        response = httpx.get(url, headers={"User-Agent": "steve-desk-pet/1.0"}, timeout=10)
        response.raise_for_status()
        return response.json()
    except (httpx.HTTPError, ValueError) as e:
        print(f"sports request failed: {url}: {type(e).__name__} {e}")
        return None


def _parse_time(raw: str) -> datetime:
    # ESPN times are UTC like "2026-11-09T00:00Z", older Pythons don't accept the Z
    return datetime.fromisoformat(raw.replace("Z", "+00:00"))


def _score(competitor: dict) -> int | None:
    # the schedule gives {"value": 4.0, "displayValue": "4"}, the scoreboard can give "4",
    # and a game that hasn't started has nothing yet
    raw = competitor.get("score")
    if isinstance(raw, dict):
        raw = raw.get("displayValue")
    if raw is None or raw == "":
        return None
    return int(float(raw)) # float first, so "4.0" works as well as "4"


def _status(event: dict) -> dict:
    # status usually sits on the competition, fall back to the event if it's not there
    competition = event["competitions"][0]
    return (competition.get("status") or event["status"])["type"]


def _split_sides(competition: dict, team: str) -> tuple[dict, dict]:
    # which competitor is our team and which is the opponent
    us = them = None
    for competitor in competition["competitors"]:
        if competitor["team"]["abbreviation"].upper() == team.upper():
            us = competitor
        else:
            them = competitor
    if us is None or them is None:
        raise KeyError(f"{team} isn't in this game") # caught like any other malformed event
    return us, them


def _local_label(when: datetime) -> str:
    # "Tue Nov 10, 4:00 PM" in Ben's time. %-I would drop the leading zero but
    # doesn't exist on Windows, so strip it by hand to work on both
    local = when.astimezone(LOCAL)
    hour = local.strftime("%I").lstrip("0")
    return f"{local.strftime('%a %b')} {local.day}, {hour}:{local.strftime('%M %p')}"


def _team_view(event: dict, team: str) -> dict:
    # one finished game, from our team's side
    competition = event["competitions"][0]
    us, them = _split_sides(competition, team)
    return {
        "team": us["team"]["abbreviation"],
        "opponent": them["team"]["abbreviation"],
        "home": us["homeAway"] == "home",
        "team_score": _score(us),
        "opponent_score": _score(them),
        "won": us["winner"],
        "detail": _status(event)["shortDetail"],
        # a 7 pm Toronto game is "tomorrow" in UTC, so convert before taking the date
        "date": _parse_time(event["date"]).astimezone(LOCAL).strftime("%Y-%m-%d"),
    }


def _last_game(sport: str, league: str, team: str) -> dict | None:
    # the most recent finished game in the last few days, or None
    url = f"https://site.api.espn.com/apis/site/v2/sports/{sport}/{league}/teams/{team}/schedule"
    data = _fetch_json(url)
    if data is None:
        return None

    now = datetime.now(timezone.utc)
    best_view = None
    best_time = None

    for event in data.get("events", []):
        try:
            if not _status(event)["completed"]:
                continue

            started = _parse_time(event["date"])
            if now - started > RECENT:
                continue

            if best_time is None or started > best_time:
                # convert now, so a game we can't read can't win and then fail later
                best_view = _team_view(event, team)
                best_time = started
        except (KeyError, IndexError, ValueError, TypeError) as e:
            # one odd event (postponed, missing a field) shouldn't lose the rest
            print(f"skipped an event: {type(e).__name__} {e}")
            continue

    return best_view


def _scoreboard(sport: str, league: str, day: str) -> list:
    # every game on one game day (day as "YYYYMMDD"), in all states, in our own shape.
    # callers pick what they want: the briefing keeps finished ones, a ticker keeps all
    url = f"https://site.api.espn.com/apis/site/v2/sports/{sport}/{league}/scoreboard?dates={day}"
    data = _fetch_json(url)
    if data is None:
        return []

    games = []
    for event in data.get("events", []):
        try:
            home = away = None
            for competitor in event["competitions"][0]["competitors"]:
                if competitor["homeAway"] == "home":
                    home = competitor
                else:
                    away = competitor
            if home is None or away is None:
                raise KeyError("game without a home and an away team")

            status = _status(event)
            games.append({
                "league": league.upper(),
                "away": away["team"]["abbreviation"],
                "away_score": _score(away),
                "home": home["team"]["abbreviation"],
                "home_score": _score(home),
                "state": status["state"],         # "pre", "in" or "post"
                "detail": status["shortDetail"],  # "Final", "2nd - 12:34", or a start time
            })
        except (KeyError, IndexError, ValueError, TypeError) as e:
            print(f"skipped a game: {type(e).__name__} {e}")
            continue

    return games


def _has_team(competition: dict, team: str) -> bool:
    # does this game have our team in it, on either side
    return any(c["team"]["abbreviation"].upper() == team.upper() for c in competition["competitors"])


def _cached_json(url: str, max_age_s: float) -> dict | None:
    # _fetch_json, but reusing the last answer if it's younger than max_age_s
    cached = _responses.get(url)
    if cached is not None and time.monotonic() - cached[0] < max_age_s:
        return cached[1]

    data = _fetch_json(url)
    if data is not None:
        # only keep good answers: after a failure the next call should try again, not wait
        _responses[url] = (time.monotonic(), data)
    return data


def _current_scoreboard(sport: str, league: str) -> dict | None:
    # ESPN's current game day for a league
    url = f"https://site.api.espn.com/apis/site/v2/sports/{sport}/{league}/scoreboard"
    return _cached_json(url, SCOREBOARD_CACHE_S)


def _find_next(data: dict, team: str, after: datetime) -> tuple[datetime, dict] | None:
    # the soonest unfinished game in a schedule that starts after `after`, as (start, event)
    next_time = None
    next_event = None
    for event in data.get("events", []):
        try:
            if _status(event)["completed"]:
                continue
            started = _parse_time(event["date"])
            if started <= after:
                continue
            if next_time is None or started < next_time:
                # check it can be read now, so a broken game can't win and then fail later
                _split_sides(event["competitions"][0], team)
                next_time = started
                next_event = event
        except (KeyError, IndexError, ValueError, TypeError) as e:
            print(f"skipped an event: {type(e).__name__} {e}")
            continue

    if next_event is None:
        return None
    return next_time, next_event


def _next_start(sport: str, league: str, team: str) -> datetime | None:
    # when our team's next game starts, for telling the board how long it can wait.
    # A game listed in the last half hour still counts: it may not have dropped the puck
    # yet, and the board should be checking every few seconds, not waiting for next week
    url = f"https://site.api.espn.com/apis/site/v2/sports/{sport}/{league}/teams/{team}/schedule"
    data = _cached_json(url, SCHEDULE_CACHE_S)
    if data is None:
        return None
    found = _find_next(data, team, datetime.now(timezone.utc) - PUCK_DROP_GRACE)
    if found is None:
        return None
    return found[0]


def _live_game(sport: str, league: str, team: str) -> dict | None:
    # our team's game today, from our side, if it's started. None if there isn't one
    data = _current_scoreboard(sport, league)
    if data is None:
        return None

    for event in data.get("events", []):
        try:
            competition = event["competitions"][0]
            if not _has_team(competition, team):
                continue

            status = _status(event)
            if status["state"] == "pre":
                return None  # today's game hasn't started, and there's only one per game day
            if status["state"] == "post":
                if datetime.now(timezone.utc) - _parse_time(event["date"]) > MAX_GAME_LENGTH:
                    return None  # an old game still on ESPN's board, after a restart say
                ended = _final_seen.setdefault(event["id"], time.monotonic())
                if time.monotonic() - ended > FINAL_KEEP_S:
                    return None  # it's been up long enough

            us, them = _split_sides(competition, team)
            for side in (us, them):
                _remember_logo(league, side["team"])
            return {
                "league": league,                   # "nhl" or "nfl", how the board reads a jump in the score
                "us": us["team"]["abbreviation"],
                "them": them["team"]["abbreviation"],
                # ESPN's own team colours as "00205b", "" when it hasn't got one. Nice to have,
                # so .get: a missing colour shouldn't lose the score
                "us_color": us["team"].get("color", ""),
                "them_color": them["team"].get("color", ""),
                "home": us["homeAway"] == "home",
                "us_score": _score(us) or 0,
                "them_score": _score(them) or 0,
                "state": status["state"],         # "in" or "post"
                "detail": status["shortDetail"],
            }
        except (KeyError, IndexError, ValueError, TypeError) as e:
            print(f"skipped a game: {type(e).__name__} {e}")
            continue

    return None


def _remember_logo(league: str, team: dict) -> None:
    # keep the logo address for /logo, if ESPN sent one
    url = team.get("logo")
    if url:
        _logo_urls[(league.lower(), team["abbreviation"].upper())] = url


def logo_url(league: str, abbreviation: str) -> str | None:
    """The logo address for a team that's been in a /game answer, None for any other."""
    return _logo_urls.get((league.lower(), abbreviation.upper()))


def _team_summary(sport: str, league: str, team: str) -> dict | None:
    # record, standing and next game, all from one schedule request
    url = f"https://site.api.espn.com/apis/site/v2/sports/{sport}/{league}/teams/{team}/schedule"
    data = _fetch_json(url)
    if data is None:
        return None

    # nice to have, so a missing one is None rather than losing the whole card
    info = data.get("team", {})

    # a game that's already under way isn't "next"
    next_game = None
    found = _find_next(data, team, datetime.now(timezone.utc))
    if found is not None:
        started, event = found
        us, them = _split_sides(event["competitions"][0], team)
        next_game = {
            "opponent": them["team"]["abbreviation"],
            "home": us["homeAway"] == "home",
            "start": _local_label(started),
        }

    return {
        "team": info.get("abbreviation", team.upper()),
        "record": info.get("recordSummary"),
        "standing": info.get("standingSummary"),
        "next_game": next_game,
    }


def get_sports() -> dict:
    return {name: _team_summary(**t) for name, t in TEAMS.items()}


def _game_now() -> dict:
    # the live answer: our teams' games that are on or just finished, in TEAMS order (the
    # board shows the first if two overlap), and when nothing's on, how long until something is
    games = []
    for name, t in TEAMS.items():
        game = _live_game(**t)
        if game is not None:
            game["id"] = name  # only this loop knows it's "leafs", _live_game just knows "tor"
            games.append(game)

    next_in_s = None
    if not games:
        now = datetime.now(timezone.utc)
        for t in TEAMS.values():
            start = _next_start(**t)
            if start is None:
                continue
            # seconds, so the board doesn't have to deal with dates or time zones.
            # A start that's just passed comes out negative, and that means "now"
            wait = max(0, int((start - now).total_seconds()))
            if next_in_s is None or wait < next_in_s:
                next_in_s = wait

    return {"games": games, "next_in_s": next_in_s}

def get_game(delay_s: int = 0) -> dict:
    # what /game sends: the live answer as it was delay_s seconds ago, so a goal shows up
    # when the stream shows it, not before. 0 means live
    snapshot = _game_now()  # outside the lock, it can wait on ESPN
    with _history_lock:
        # the time is taken inside, so snapshots always go in oldest first
        now = time.monotonic()
        _remember(snapshot, now)
        return _as_of(now - delay_s)

def _remember(snapshot: dict, now: float) -> None:
    # write down what /game said at `now`, and drop what no delay can ask for anymore.
    # One snapshot older than the longest delay stays, it's the answer for that delay
    _history.append((now, snapshot))
    cutoff = now - MAX_DELAY_S
    while len(_history) >= 2 and _history[1][0] <= cutoff:
        _history.popleft()

def _as_of(when: float) -> dict:
    # what /game said at `when`: the newest snapshot at or before it. Walks back from
    # the newest, so a normal delay is found in a few steps.
    # get_game always remembers before asking, so the history is never empty here
    for t, snapshot in reversed(_history):
        if t <= when:
            return snapshot
    # nothing that old yet (just restarted, say): the oldest we have is the closest we
    # can get, even if it's a little ahead of the stream for the first minute
    return _history[0][1]


if __name__ == "__main__":
    # only runs with `python sports.py`, not when main.py imports this
    import json
    print(json.dumps(get_sports(), indent=2))
    print(json.dumps(get_game(), indent=2))