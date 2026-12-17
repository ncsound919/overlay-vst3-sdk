"""Bridge from Recourse composer output to forge briefs.

Recourse composes harmony, groove and arrangement; the forge designs the
timbre. A composed ``Track`` therefore becomes a brief: its style picks the
forge archetype, its event density moves motion/transience, its bar count adds
space, and its key mode tilts brightness.
"""

from __future__ import annotations

from typing import Any

from .brief import Brief

STYLE_HINTS: dict[str, str] = {
    "lo-fi": "lofi-keys",
    "lofi": "lofi-keys",
    "jazz": "keys",
    "house": "seq",
    "techno": "seq",
    "ambient": "texture",
    "drone": "texture",
    "trap": "bass",
    "hip-hop": "bass",
    "dnb": "lead",
    "rock": "brass",
}


def brief_from_track(track: dict[str, Any]) -> Brief:
    style = str(track.get("style", "")).lower()
    hint = STYLE_HINTS.get(style, "keys")
    events = track.get("events") or []
    chords = track.get("chords") or []
    bars = int(track.get("bars") or len(chords) or 4)
    density = min(1.0, len(events) / max(16, bars * 16))
    major = bool(track.get("major", True))
    bias = {
        "motion": round(0.12 + density * 0.30, 3),
        "transient": 0.20 if density > 0.5 else -0.10,
        "space": 0.20 if bars >= 8 else 0.0,
        "brightness": 0.10 if major else -0.15,
        "width": 0.10 if len(chords) > 2 else 0.0,
    }
    return Brief(
        text=f"recourse:{style}" if style else "recourse",
        style_hint=hint,
        bias=bias,
        tags=(style,) if style else (),
    )


def phrase_summary(track: dict[str, Any]) -> dict[str, Any]:
    """Compact musical context to keep next to a generated bank."""
    chords = track.get("chords") or []
    return {
        "title": track.get("title"),
        "style": track.get("style"),
        "bpm": track.get("bpm"),
        "bars": track.get("bars") or len(chords),
        "seed": track.get("seed"),
        "major": track.get("major"),
        "chords": [
            f"{chord.get('rootPc')}:{chord.get('quality')}" for chord in chords
        ],
        "events": len(track.get("events") or []),
    }
