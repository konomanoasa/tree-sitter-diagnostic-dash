import assert from "node:assert/strict";
import { test } from "node:test";
import Dash from "@konomanoasa/tree-sitter-diagnostic-dash";
import Parser from "tree-sitter";
import { diagnosticStructure } from "./support/cst.js";
import { parse } from "./support/parser.js";
import cases from "./support/parser-cases.json" with { type: "json" };
import { workloads } from "./support/workloads.js";

for (const fixture of cases) {
  test(fixture.name, () => {
    const actual = parse(fixture.source);
    assert.deepEqual(actual.issues, fixture.expected);
    if (fixture.structure)
      assert.equal(diagnosticStructure(actual.tree), fixture.structure);
  });
}

for (const { name, expectedFaults, samples } of workloads) {
  for (const { count, source } of samples) {
    test(`${name} at size ${count} preserves the expected faults`, () => {
      const parser = new Parser();
      parser.setLanguage(Dash);
      const bytes = Buffer.byteLength(source);
      const root = parser.parse(source, null, {
        bufferSize: bytes * 2 + 16,
      }).rootNode;
      assert.equal(root.type, "program");
      assert.equal(root.hasError, false);
      const issues = root.descendantsOfType("syntax_issue");
      assert.deepEqual(
        issues.map((issue) => issue.childForFieldName("fault")?.type),
        expectedFaults,
      );
    });
  }
}
