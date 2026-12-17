import test from "node:test";
import assert from "node:assert/strict";
import { parseEntry, formatParamParts, formatParamValue, paramDefaults } from "../src/params.ts";

test("parseEntry accepts plain numbers and common units", () => {
  assert.equal(parseEntry("0"), 0);
  assert.equal(parseEntry("-5.5"), -5.5);
  assert.equal(parseEntry("250 Hz"), 250);
  assert.equal(parseEntry("10k"), 10000);
  assert.equal(parseEntry("1.5kHz"), 1500);
  assert.equal(parseEntry("\u22121.2 dB"), -1.2, "typographic minus");
  assert.equal(parseEntry("1,5"), 1.5, "comma decimal");
  assert.equal(parseEntry("60%"), 0.6);
  assert.equal(parseEntry("  7 st "), 7);
});

test("parseEntry rejects malformed input", () => {
  assert.equal(parseEntry(""), null);
  assert.equal(parseEntry("abc"), null);
  assert.equal(parseEntry("1.2.3"), null);
  assert.equal(parseEntry("10 20"), null);
  assert.equal(parseEntry("--5"), null);
  assert.equal(parseEntry("5 xyz"), null);
});

test("formatParamParts formats by unit label", () => {
  assert.deepEqual(formatParamParts(3.14159, "st", -24, 24), { value: "+3.14", unit: "st" });
  assert.deepEqual(formatParamParts(-1.2, "dB", -24, 12), { value: "\u22121.2", unit: "dB" });
  assert.deepEqual(formatParamParts(12.345, "Hz", 0.01, 20), { value: "12.35", unit: "Hz" });
  assert.deepEqual(formatParamParts(120.4, "ms", 5, 1000), { value: "120", unit: "ms" });
  assert.deepEqual(formatParamParts(2, "deg", -7, 7), { value: "+2", unit: "deg" });
  assert.deepEqual(formatParamParts(0.5, "", 0, 1), { value: "50", unit: "%" }, "unit range renders as percent");
  assert.deepEqual(formatParamParts(0.25, "", 0, 2), { value: "0.25", unit: "" });
  assert.deepEqual(formatParamParts(60, "", 0, 127, "referenceNote"), { value: "C4", unit: "" });
});

test("formatParamValue joins value and unit", () => {
  assert.equal(formatParamValue(-1.2, "dB", -24, 12), "\u22121.2 dB");
  assert.equal(formatParamValue(0.5, "", 0, 1), "50 %");
  assert.equal(formatParamValue(60, "", 0, 127, "referenceNote"), "C4");
});

test("paramDefaults mirrors the C++ layout for every voice", () => {
  for (let v = 0; v < 8; v++) {
    for (const k of ["degree", "detune", "level", "pan"]) {
      assert.ok(`v${v}${k}` in paramDefaults, `v${v}${k} has a default`);
    }
  }
  assert.deepEqual(
    [paramDefaults.v0degree, paramDefaults.v1degree, paramDefaults.v2degree],
    [2, 4, -2],
    "first three voice intervals match the C++ defaults",
  );
});
