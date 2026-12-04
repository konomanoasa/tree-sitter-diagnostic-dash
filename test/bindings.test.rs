use konomanoasa_tree_sitter_diagnostic_dash as grammar;
use tree_sitter::Parser;

#[test]
fn parses_source_and_exposes_faults() {
  let source = "cat >\n";
  let language = grammar::LANGUAGE.into();
  let mut parser = Parser::new();
  parser.set_language(&language).unwrap();
  assert_eq!(language.name(), Some("diagnostic_dash"));
  let tree = parser.parse(source, None).unwrap();
  let root = tree.root_node();
  assert_eq!(root.kind(), "program");
  assert_eq!(root.byte_range(), 0..source.len());
  assert!(!root.has_error());
  assert!(root.to_sexp().contains("fault: (redirect_target_gap)"));
  assert!(grammar::NODE_TYPES.contains("\"redirect_target_gap\""));
}
