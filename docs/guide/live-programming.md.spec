---
title: "Live programming"
prompt: |
  Write a guide to changing an Otium program while it runs, for a programmer who
  knows some Lisp and is learning Otium. They should come away understanding why
  Otium is built for live changes, what happens to existing callers and state
  when code is redefined or reloaded, and how to work against a running program
  with the development server.
---

## Theme

The examples run a small weather station that takes a reading every second and
prints it. The reader changes how it is printed while it runs, without losing
the readings so far. Use the same names through the page.

## Cover

Open with why: restarting a program loses the state it had built up, which is
often what you were looking at.

Then, in order:

1. Start the station with the development server, and leave it running. Show
   the whole program and the command.
2. Ask it a question and change something from another terminal with
   `tools/otium-dev`: evaluate an expression, then edit the file and load it.
   Say that changes belong in the file, and that evaluating is for questions
   and small experiments.
3. What a load does: `def` replaces, `defonce` keeps. Callers see the new
   function, because a name is looked up when it is called.
4. What doesn't follow: a function value that was saved, such as a callback,
   keeps its old code, and so does a loop that is already running. Show how to
   write a callback that follows changes.
5. What a load leaves behind: definitions you deleted from the file, and the
   first half of a file that failed part way. Macros need their callers loaded
   again, with a link to [Macros](macros.md).
6. Changing a class while instances of it exist, in a sentence, with a link to
   [Records and classes](classes.md).
7. When the program is stuck or paused: how to interrupt it, look around, and
   continue or abort.

Also mention `(require name :reload)` for doing the same from the REPL. Link to
[User interface](../libraries/ui.md), where this is most useful.

Read `.agents/skills/otium-dev/SKILL.md` for how the client works. run_otium
stops a program after 20 seconds and can't run the client, so check the Otium
code by itself with a loop that ends, and take the commands and their options
from `tools/otium_tools/`. Don't show output from a command you couldn't run.
