import assert from "node:assert/strict";
import { test } from "node:test";
import Dash from "@konomanoasa/tree-sitter-diagnostic-dash";
import Parser from "tree-sitter";
import cases from "./support/parser-cases.json" with { type: "json" };

const nestingLimit = 128;

function diagnosticNodes(node) {
  return [
    node.type,
    node.startIndex,
    node.endIndex,
    ...node.children.flatMap((child, index) =>
      child.type === "source"
        ? []
        : [[node.fieldNameForChild(index), diagnosticNodes(child)]],
    ),
  ];
}

test("a reused parser retains diagnostic fields and ranges after an interrupted fresh parse", () => {
  const parser = new Parser();
  parser.setLanguage(Dash);
  const insideLimit = "$(".repeat(nestingLimit) + ")".repeat(nestingLimit);
  const atLimit = parser.parse(insideLimit).rootNode;
  assert.equal(atLimit.type, "program");
  assert.equal(atLimit.hasError, false);
  assert.deepEqual(atLimit.descendantsOfType("syntax_issue"), []);
  const overLimit =
    "$(".repeat(nestingLimit + 1) + ")".repeat(nestingLimit + 1);
  for (const fixture of cases) {
    const first = parser.parse(fixture.source).rootNode;
    assert.equal(first.type, "program", fixture.name);
    assert.equal(first.hasError, false, fixture.name);
    const expected = diagnosticNodes(first);
    const interrupted = parser.parse(overLimit).rootNode;
    assert.ok(interrupted.hasError);
    assert.deepEqual(interrupted.descendantsOfType("syntax_issue"), []);
    parser.parse("cat <<'A' <<B\n$(literal\nA\n$(bad");
    const again = parser.parse(fixture.source).rootNode;
    assert.equal(again.hasError, false, fixture.name);
    assert.deepEqual(diagnosticNodes(again), expected, fixture.name);
  }
});
