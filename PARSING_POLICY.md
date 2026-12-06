# Parsing Policy

`diagnostic_dash` parses source using the default settings of [dash](https://manpages.debian.org/experimental/dash/dash.1.en.html) 0.5.13.6.

These commands are parsed without changing how subsequent source is parsed.

| Command            | Effects not applied                 |
| ------------------ | ----------------------------------- |
| `alias`, `unalias` | Alias substitution and definitions. |
| `set`              | Shell option changes.               |
