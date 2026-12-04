import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import { mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { after, before, test } from "node:test";
import { buildParser, cli, libraryName } from "../scripts/tree-sitter.js";
import { workloads } from "./support/workloads.js";

const directory = mkdtempSync(join(tmpdir(), "diagnostic-dash-perf-"));
const library = join(directory, libraryName);
before(() => buildParser(library));
after(() => rmSync(directory, { recursive: true, force: true }));

function sample(path, bytes) {
  const args = [
    "parse",
    "--lib-path",
    library,
    "--lang-name",
    "diagnostic_dash",
    "--encoding",
    "utf8",
    "--quiet",
    "--json-summary",
    path,
  ];
  const mac = process.platform === "darwin";
  const timed = mac || process.platform === "linux";
  const result = spawnSync(
    timed ? "/usr/bin/time" : cli,
    timed ? [...(mac ? ["-l"] : ["-f", "MAX_RSS_KIB=%M"]), cli, ...args] : args,
    {
      encoding: "utf8",
      timeout: 60_000,
      env: { ...process.env, LC_ALL: "C", NO_COLOR: "1" },
    },
  );
  assert.ifError(result.error);
  assert.equal(result.status, 0, result.stderr + result.stdout);
  const start = result.stdout.indexOf('{\n  "parse_summaries"');
  assert.notEqual(start, -1, result.stdout);
  const {
    parse_summaries: [summary],
  } = JSON.parse(result.stdout.slice(start));
  assert.ok(summary.successful);
  assert.equal(summary.bytes, bytes);
  const ms = summary.duration.secs * 1000 + summary.duration.nanos / 1e6;
  assert.ok(Number.isFinite(ms) && ms >= 0);
  if (!timed) return { ms, rss: null };
  const match = mac
    ? /([0-9]+) +maximum resident set size/.exec(result.stderr)
    : /MAX_RSS_KIB=([0-9]+)/.exec(result.stderr);
  assert.ok(match, result.stderr);
  return { ms, rss: Number(match[1]) * (mac ? 1 : 1024) };
}

for (const { name, samples: inputs } of workloads) {
  test(`fresh parse of ${name}`, (context) => {
    let previous;
    for (const { count, source } of inputs) {
      const bytes = Buffer.byteLength(source);
      const path = join(directory, "input.dash");
      writeFileSync(path, source);
      sample(path, bytes);
      const samples = Array.from({ length: 3 }, () => sample(path, bytes));
      const medianMs = samples.map((item) => item.ms).sort((a, b) => a - b)[1];
      const rss = samples
        .map((item) => item.rss)
        .filter((value) => value !== null);
      const peakRssBytes = rss.length ? Math.max(...rss) : null;
      context.diagnostic(
        JSON.stringify({ count, bytes, medianMs, peakRssBytes }),
      );
      if (previous) {
        const ratio = bytes / previous.bytes;
        assert.ok(medianMs < previous.medianMs * ratio * 2 + 100);
        if (peakRssBytes !== null && previous.peakRssBytes !== null)
          assert.ok(
            peakRssBytes <=
              previous.peakRssBytes * ratio * 2 + 32 * 1024 * 1024,
          );
      }
      previous = { bytes, medianMs, peakRssBytes };
    }
  });
}
