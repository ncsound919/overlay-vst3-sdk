"""Preset naming.

Names read like a sound designer's patch list: an adjective from the style's
palette, a noun from the engine's palette, optionally a roman-numeral variant.
The generator is seeded and never repeats a name inside a bank.
"""

from __future__ import annotations

from .rng import Rng
from .design import Style

_ADJECTIVES: dict[str, tuple[str, ...]] = {
    "keys": ("Dusty", "Velvet", "Tape", "Worn", "Mellow", "Hazy", "Amber", "Soft"),
    "pad": ("Glass", "Ethereal", "Lunar", "Mist", "Halo", "Bloom", "Slow", "Wide"),
    "bass": ("Deep", "Iron", "Rubber", "Gravel", "Sub", "Low", "Heavy", "Dark"),
    "pluck": ("Bright", "Glass", "Spark", "Ping", "Crystal", "Tight", "Neon", "Snap"),
    "lead": ("Amber", "Screaming", "Sharp", "Neon", "Cut", "Hot", "Wire", "Solar"),
    "texture": ("Static", "Noise", "Ghost", "Drift", "Rain", "Film", "Vapor", "Rust"),
    "seq": ("Glitch", "Arcade", "Pulse", "Stepper", "Clock", "Byte", "Grid", "Ticker"),
    "fx": ("Cosmic", "Broken", "Warp", "Sonic", "Raw", "Debris", "Void", "Splash"),
    "organ": ("Church", "Reed", "Tone", "Round", "Warm", "Stacked", "Hollow", "Grand"),
    "bell": ("Silver", "Frost", "Tiny", "Far", "Chime", "Cold", "Bright", "Spectral"),
    "brass": ("Bronze", "Bold", "Wide", "Golden", "Blown", "Royal", "Cutting", "Smooth"),
}

_NOUNS: dict[str, tuple[str, ...]] = {
    "wavechip": ("Vector", "Chip", "Wafer", "Pulse", "Nibble", "Silicon", "Frame", "Lane", "Fuse", "Pixel"),
    "overlay80": ("Horizon", "Athena", "Apollo", "Nyx", "Zeus", "Quadrant", "Ribbon", "Comet", "Prism", "Orbit"),
    "perry": ("Rhodes", "Circuit", "Dust", "Horizon", "Engine", "Tape", "Bloom", "Signal", "Sleeve", "Relay"),
}

_ROMAN = ("II", "III", "IV", "V", "VI", "VII", "VIII", "IX", "X", "XI", "XII")


def name_for(engine: str, style: Style, rng: Rng, used: set[str]) -> str:
    adjectives = _ADJECTIVES.get(style.archetype, _ADJECTIVES["texture"])
    nouns = _NOUNS.get(engine, _NOUNS["perry"])
    for attempt in range(64):
        adjective = rng.pick(adjectives)
        noun = rng.pick(nouns)
        name = f"{adjective} {noun}"
        if attempt >= 12:
            name = f"{name} {rng.pick(_ROMAN)}"
        if name not in used:
            used.add(name)
            return name
    base = f"{style.label} {len(used) + 1:03d}"
    used.add(base)
    return base
