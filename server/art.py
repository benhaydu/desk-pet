import io
import struct

import httpx
from PIL import Image, ImageOps

from sports import logo_url
from spotify import art_url

# the last cover sent, so a board that asks again (after a reboot, say) doesn't cost a download
_cached_key = None   # (art_id, size)
_cached_bytes = b""

# logos: a few teams a night, two sizes each, so keep them all until there are too many
_logos: dict[tuple[str, str, int], bytes] = {}
LOGOS_KEPT = 32

# logos are drawn on a round light disc on the board, so dark logos still show on black.
# The see-through parts get this colour, the board only keeps the pixels inside the circle
LOGO_DISC = (236, 240, 245)
LOGO_FILL = 0.84  # how much of the disc the logo itself covers


def rgb565(r: int, g: int, b: int) -> int:
    # the screen's 16-bit colour: 5 bits red, 6 green (eyes are most sensitive to it), 5 blue
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


def to_rgb565(image_bytes: bytes, size: int) -> bytes:
    """Any image file's bytes in, size x size raw RGB565 out, row by row, low byte first."""
    image = Image.open(io.BytesIO(image_bytes)).convert("RGB")
    # covers are nearly always square already, fit crops anything that isn't instead of squashing it
    image = ImageOps.fit(image, (size, size), Image.Resampling.LANCZOS)
    values = [rgb565(r, g, b) for r, g, b in image.getdata()]
    # "<" is low byte first, which is how the ESP32 keeps a uint16_t in memory,
    # so the board can read these bytes straight into a uint16_t array
    return struct.pack(f"<{len(values)}H", *values)


def album_art(art_id: str, size: int) -> bytes | None:
    """The cover for an album /now-playing has mentioned, or None for any other id."""
    global _cached_key, _cached_bytes

    if _cached_key == (art_id, size):
        return _cached_bytes

    # only URLs Spotify itself gave us, never one a request made up
    url = art_url(art_id)
    if url is None:
        return None

    resp = httpx.get(url, timeout=10)
    resp.raise_for_status()  # a failed download becomes an httpx.HTTPError, main turns it into a 502

    data = to_rgb565(resp.content, size)
    _cached_key = (art_id, size)
    _cached_bytes = data
    return data


def to_disc_rgb565(image_bytes: bytes, size: int) -> bytes:
    """A logo with a see-through background in, size x size RGB565 on the disc colour out."""
    logo = Image.open(io.BytesIO(image_bytes)).convert("RGBA")
    inner = max(1, round(size * LOGO_FILL))
    logo.thumbnail((inner, inner), Image.Resampling.LANCZOS)  # keeps its shape, fits inside
    square = Image.new("RGBA", (size, size), LOGO_DISC + (255,))
    # centred, and alpha_composite blends the logo's soft edges into the disc
    square.alpha_composite(logo, ((size - logo.width) // 2, (size - logo.height) // 2))
    values = [rgb565(r, g, b) for r, g, b, _ in square.getdata()]
    return struct.pack(f"<{len(values)}H", *values)


def team_logo(league: str, abbreviation: str, size: int) -> bytes | None:
    """A team's logo for the board, or None for a team /game hasn't mentioned."""
    key = (league.lower(), abbreviation.upper(), size)
    if key in _logos:
        return _logos[key]

    url = logo_url(league, abbreviation)
    if url is None:
        return None

    resp = httpx.get(url, timeout=10)
    resp.raise_for_status()

    if len(_logos) >= LOGOS_KEPT:
        _logos.clear()  # simplest way to stay small, they're quick to fetch again
    _logos[key] = to_disc_rgb565(resp.content, size)
    return _logos[key]