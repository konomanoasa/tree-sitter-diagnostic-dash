import assert from "node:assert/strict";
import { test } from "node:test";
import language from "@konomanoasa/tree-sitter-diagnostic-dash";
import Parser from "tree-sitter";

test("Node.js language exposes a missing redirection target as a fault and provides node metadata", () => {
  const parser = new Parser();
  parser.setLanguage(language);
  assert.equal(parser.getLanguage(), language);
  const source = "cat >\n";
  const root = parser.parse(source).rootNode;
  assert.equal(root.type, "program");
  assert.equal(root.hasError, false);
  assert.equal(root.text, source);
  assert.match(root.toString(), /fault: \(redirect_target_gap\)/);
  assert.ok(
    language.nodeTypeInfo.some(
      (node) => node.type === "redirect_target_gap" && node.named,
    ),
  );
});
