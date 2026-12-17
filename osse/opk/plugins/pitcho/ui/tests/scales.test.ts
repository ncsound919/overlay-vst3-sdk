import test from "node:test";
import assert from "node:assert/strict";
import { NOTE_NAMES, SCALES, SCALE_NAMES, noteName, degreeSemitones } from "../src/scales.ts";

test("scale tables are structurally sane", () => {
  assert.equal(SCALES.length, SCALE_NAMES.length, "every scale has a name");
  assert.equal(NOTE_NAMES.length, 12);
  SCALES.forEach((s, i) => {
    assert.ok(s.length >= 5, `scale ${i} has at least 5 degrees`);
    const uniq = new Set(s);
    assert.equal(uniq.size, s.length, `scale ${i} has no duplicate degrees`);
    for (let d = 1; d < s.length; d++) assert.ok(s[d] > s[d - 1], `scale ${i} is ascending`);
    for (const v of s) assert.ok(v >= 0 && v < 12, `scale ${i} degree ${v} fits one octave`);
  });
  assert.equal(SCALES[0].length, 12, "chromatic scale has all 12 notes");
});

test("noteName maps MIDI numbers to scientific pitch", () => {
  assert.equal(noteName(60), "C4");
  assert.equal(noteName(69), "A4");
  assert.equal(noteName(0), "C-1");
  assert.equal(noteName(127), "G9");
  assert.equal(noteName(60.4), "C4", "fractional input rounds");
  assert.equal(noteName(-1), "B-2", "negative input wraps correctly");
});

test("degreeSemitones walks scale degrees across octaves", () => {
  const major = SCALES[1];
  assert.equal(degreeSemitones(major, 0), 0);
  assert.equal(degreeSemitones(major, 1), 2);
  assert.equal(degreeSemitones(major, 7), 12, "one octave up");
  assert.equal(degreeSemitones(major, -1), -1, "one degree below the root");
  assert.equal(degreeSemitones(major, -7), -12, "one octave down");
  assert.equal(degreeSemitones([], 3), 0, "empty scale is a no-op");
});
