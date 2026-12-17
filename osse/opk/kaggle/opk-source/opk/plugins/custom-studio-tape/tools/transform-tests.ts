#!/usr/bin/env bun
/**
 * One-off transform: turns the source JUCE unit-test suite into the Catch2
 * suite. Not part of the build; kept so the port is reproducible.
 */
import { readFileSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';

const PLUGIN = resolve(import.meta.dir, '..');
const SOURCE = 'E:/VST PLUGINS/Custom-Studio-Tape/native/Tests/ComponentDspTests.cpp';

let text = readFileSync(SOURCE, 'utf8');

// Drop the JUCE include; the port header brings the compat surface.
text = text.replace(/#include <juce_audio_basics\/juce_audio_basics\.h>\r?\n/, '');
text = text.replace(/#include "TapeMachine\/(Components|Dsp|TapeMachineApi)\.h"\r?\n/g, '');

// Test classes derive from the local Catch2 harness.
text = text.replace(/class (\w+) final : public juce::UnitTest/g, 'class $1 final : public MachineTest');
text = text.replace(/(\w+)\(\) : juce::UnitTest \("([^"]+)"\) \{\}/g, '$1() : MachineTest("$2") {}');

// juce::Array<juce::var> { ... } -> nlohmann array.
text = text.replace(/juce::Array<juce::var> \{([^}]*)\}/g, 'nlohmann::json::array({$1})');

// juce::var -> nlohmann::json.
text = text.replace(/juce::var/g, 'nlohmann::json');

// DynamicObject property writes.
text = text.replace(/auto\* p = (\w+)\.params\.getDynamicObject\(\);/g, 'auto* p = &$1.params;');
text = text.replace(/(\w+)->setProperty \(("[^"]*"), (.*?)\);/g, '(*$1)[$2] = $3;');
// One property write is wrapped over two lines in the source.
text = text.replace(/o->setProperty \("printThroughDelayMs", ([\s\S]*?)\);/,
                    'o["printThroughDelayMs"] = $1;');
text = text.replace(/(\w+)\.params\.getDynamicObject\(\)->setProperty \(("[^"]*"), (.*?)\);/g,
                    '$1.params[$2] = $3;');
text = text.replace(/(\w+)\.getDynamicObject\(\)->setProperty \(("[^"]*"), (.*?)\);/g,
                    '$1[$2] = $3;');

// Telemetry probes: the port returns std::optional<Probe> instead of juce::var.
text = text.replace(
  /const auto t = dut\.comp->telemetry\(\);\r?\n(\s*)const auto p = t\.getProperty \(juce::Identifier \("probe"\), nlohmann::json\(\)\);\r?\n\s*series\.push_back \(\(double\) p\.getProperty \(juce::Identifier \(key\), nlohmann::json\(\)\)\);/,
  'const auto probe = dut.comp->telemetry();\n$1series.push_back (probe ? probe->get (key) : 0.0);');
text = text.replace(
  /const auto t = c\.telemetry\(\);\r?\n\s*const auto p = t\.getProperty \(juce::Identifier \("probe"\), nlohmann::json\(\)\);\r?\n\s*return \(double\) p\.getProperty \(juce::Identifier \(key\), nlohmann::json\(\)\);/,
  'const auto probe = c.telemetry();\n        return probe ? probe->get (key) : 0.0;');
text = text.replace(/expect \(a\.comp->telemetry\(\)\.isVoid\(\), "cosmetic slot returns a void var"\);/,
                    'expect (! a.comp->telemetry().has_value(), "cosmetic slot returns no probe");');

// gset/spec build plain json objects.
text = text.replace(/auto\* o = new juce::DynamicObject\(\);/g, 'nlohmann::json o = nlohmann::json::object();');
text = text.replace(/\(\*o\)\[/g, 'o[');
text = text.replace(/o->setProperty \(kv\.first, kv\.second\);/g, 'o[kv.first] = kv.second;');
text = text.replace(/return nlohmann::json \(o\);/g, 'return o;');
text = text.replace(/s\.params = nlohmann::json \(o\);/g, 's.params = o;');

// beginTest blocks become Catch2 sections. The source statement ends with a
// semicolon; a SECTION must own the following block, so drop it.
text = text.replace(/beginTest \(/g, 'SECTION (');
text = text.replace(/SECTION \(("[^"]*")\);/g, 'SECTION ($1)');

// Static UnitTest registrations become Catch2 test cases.
const registrations = [...text.matchAll(/static (\w+Tests)\s+(\w+);/g)].map((m) => m[1]);
text = text.replace(/static \w+Tests\s+\w+;\n?/g, '');

// The trailing "}\n}" closes the anonymous namespace and tape::tests. Insert
// the TEST_CASE entry points between them.
const runner = registrations
  .map((name) => `TEST_CASE("${name}", "[tape]") {\n    ${name}{}.runTest();\n}`)
  .join('\n\n');

const tail = /\}\r?\n\}\s*$/.exec(text);
if (!tail) throw new Error('could not find the namespace tail');
text = `${text.slice(0, tail.index)}}\n\n${runner}\n} // namespace tape::tests\n`;

const header = readFileSync(join(PLUGIN, 'tools', 'test-header.txt'), 'utf8');
writeFileSync(join(PLUGIN, 'src', 'CustomStudioTapePluginTests.cpp'), header + text);
console.log(`wrote src/CustomStudioTapePluginTests.cpp (${registrations.length} test classes)`);
