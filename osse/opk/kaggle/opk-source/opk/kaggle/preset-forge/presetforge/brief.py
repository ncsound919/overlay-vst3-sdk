"""Natural-language briefs -> style preference + trait bias.

Fast sound design starts with a sentence, not a parameter grid. Keywords map
onto the same trait vocabulary the generator already uses, so "warm wide pad
with slow movement" narrows the search without a bespoke prompt per engine.
"""

from __future__ import annotations

from dataclasses import dataclass

# keyword -> (style archetype hint, trait deltas)
KEYWORDS: dict[str, tuple[str | None, dict[str, float]]] = {
    "warm": ("keys", {"brightness": -0.15, "grit": 0.08}),
    "dark": (None, {"brightness": -0.25}),
    "bright": (None, {"brightness": 0.25}),
    "harsh": (None, {"brightness": 0.15, "grit": 0.2, "resonance": 0.15}),
    "clean": (None, {"grit": -0.25}),
    "dirty": (None, {"grit": 0.25}),
    "wide": (None, {"width": 0.3}),
    "narrow": (None, {"width": -0.3}),
    "mono": (None, {"width": -0.4}),
    "pluck": ("pluck", {"transient": 0.3}),
    "plucky": ("pluck", {"transient": 0.3}),
    "pad": ("pad", {"transient": -0.2}),
    "slow": (None, {"transient": -0.25}),
    "fast": (None, {"transient": 0.2}),
    "bass": ("bass", {"lowend": 0.3}),
    "sub": ("bass", {"lowend": 0.3, "brightness": -0.2}),
    "lead": ("lead", {}),
    "keys": ("keys", {}),
    "organ": ("organ", {}),
    "bell": ("bell", {}),
    "brass": ("brass", {}),
    "motion": ("texture", {"motion": 0.3}),
    "moving": ("texture", {"motion": 0.25}),
    "evolving": ("texture", {"motion": 0.25, "space": 0.2}),
    "spacey": (None, {"space": 0.3}),
    "dry": (None, {"space": -0.3}),
    "huge": (None, {"space": 0.25, "width": 0.2}),
    "tiny": (None, {"space": -0.2, "width": -0.2}),
    "aggressive": ("lead", {"grit": 0.3, "brightness": 0.15}),
    "glitch": ("fx", {"motion": 0.3, "wildness": 0.3}),
    "weird": ("fx", {"wildness": 0.35}),
    "lofi": ("lofi-keys", {"grit": 0.15, "brightness": -0.2}),
    "vintage": ("keys", {"brightness": -0.1, "grit": 0.1}),
    "arp": ("seq", {"motion": 0.3}),
    "sequence": ("seq", {"motion": 0.3}),
    "rhythmic": ("seq", {"motion": 0.2, "transient": 0.2}),
    "ambient": ("texture", {"space": 0.3, "transient": -0.2}),
    "drone": ("texture", {"motion": 0.2, "space": 0.25, "transient": -0.3}),
    "punchy": (None, {"transient": 0.25, "grit": 0.1}),
    "soft": (None, {"transient": -0.15, "grit": -0.1}),
}


@dataclass(frozen=True)
class Brief:
    text: str
    style_hint: str | None
    bias: dict[str, float]
    tags: tuple[str, ...]

    def describe(self) -> str:
        parts = []
        if self.style_hint:
            parts.append(f"style~{self.style_hint}")
        for key, value in sorted(self.bias.items()):
            parts.append(f"{key}{value:+.2f}")
        return ", ".join(parts) or "no constraints"


def parse_brief(text: str) -> Brief:
    words = [
        word.strip(".,;:!?()[]").lower()
        for word in text.replace("-", " ").split()
    ]
    bias: dict[str, float] = {}
    hints: list[str] = []
    tags: list[str] = []
    for word in words:
        entry = KEYWORDS.get(word)
        if entry is None:
            continue
        hint, deltas = entry
        tags.append(word)
        if hint:
            hints.append(hint)
        for key, value in deltas.items():
            bias[key] = bias.get(key, 0.0) + value
    # Later, more specific words should win over earlier generic ones.
    style_hint = hints[-1] if hints else None
    return Brief(
        text=text,
        style_hint=style_hint,
        bias={key: max(-0.5, min(0.5, value)) for key, value in bias.items()},
        tags=tuple(tags),
    )


def merge_briefs(first: Brief, second: Brief) -> Brief:
    """Combine two briefs; the second one's style hint wins."""
    bias = dict(first.bias)
    for key, value in second.bias.items():
        bias[key] = max(-0.5, min(0.5, bias.get(key, 0.0) + value))
    return Brief(
        text=f"{first.text} {second.text}".strip(),
        style_hint=second.style_hint or first.style_hint,
        bias=bias,
        tags=first.tags + second.tags,
    )
