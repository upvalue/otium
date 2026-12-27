---
title: "Live programming"
prompt: |
  Write a guide to changing a running Otium program in Otium for a programmer who knows some
  Lisp and is learning Otium. They should come away understanding why Otium is built for live changes,
  what happens to existing callers and state when code is redefined or
  reloaded, and how to work against a running program with the development
  server.
---

## Cover

- That namespace references are live and redefinition reaches callers; a
  saved function value keeps its old code, and how to retain a callback that
  follows redefinition.
- `defonce` vs `def` across reloads.
- `require ... :reload` and what it does and doesn't do.
- Running a program with the development server and using `tools/otium-dev`
  to evaluate code and reload files.
