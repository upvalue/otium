---
title: "Lint and diagnostics"
prompt: |
  Write a guide to using lint and reading error reports in Otium, for a programmer
  who knows some Lisp and is learning Otium. They should come away able to read an
  error report to find the problem in their source, run lint, and act on a warning
  or deliberately silence it.
---

## Theme

The examples come from one short file that works out parcel postage and has a
few mistakes in it. The reader finds and fixes them one at a time. Use the same
names through the page.

## Cover

Open with the difference: an error report says what went wrong when the program
ran, and lint finds likely mistakes without running the program's own work.

Then, in order:

1. Reading an error report: run the file, show the report, and go through its
   parts: the code, the message, the place in the source, and the notes about
   where it was called from. Show `otium explain` for more about a code.
2. Running lint on the file, and reading one finding. Say what kinds of
   mistakes it looks for, with two or three examples and not the whole list.
   Show the command that lists the rules.
3. Which findings make the command fail, and how to make warnings fail too, for
   use in a script.
4. Silencing a rule for one form, with a reason, and when that is right.
   Prefer fixing the code.
5. Setting a rule for a whole project in `project.ot`.

Say that lint loads the files a program requires and runs macros to check
names, and how to turn that off. End with a sentence on `otium fmt`, which
formats a file.

Run every command shown with run_otium and copy its real output. Leave out the
JSON format and the development server.
