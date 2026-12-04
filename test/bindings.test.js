import assert from "node:assert/strict";
import { test } from "node:test";
import DiagnosticDash from "@konomanoasa/tree-sitter-diagnostic-dash";
import Parser from "tree-sitter";

test("Node.js language exposes a missing redirection target as a fault and provides node metadata", () => {
  const parser = new Parser();
  parser.setLanguage(DiagnosticDash);
  const source = "cat >\n";
  const tree = parser.parse(source);
  assert.equal(tree.rootNode.type, "program");
  assert.equal(tree.rootNode.hasError, false);
  assert.equal(tree.rootNode.text, source);
  assert.match(tree.rootNode.toString(), /fault: \(redirect_target_gap\)/);
  assert.ok(
    DiagnosticDash.nodeTypeInfo.some(
      (node) => node.type === "redirect_target_gap" && node.named,
    ),
  );
});
