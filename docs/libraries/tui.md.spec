---
title: "Terminal interface"
prompt: |
  Write a guide to building full-screen terminal programs with `otium.tui`, for a
  programmer who has read the guide to `otium.ui` and is learning Otium. They
  should come away able to build a small terminal program, feed it messages from
  other threads, change it while it runs, and test it without a terminal.
---

## Theme

The examples build one program, a birdwatcher's list of sightings: a count at the top, a
list that scrolls, and a field at the bottom to add a bird. A second observer's sighting
arrives as a message, and must not disturb what is being typed. `birds.ot`, namespace `birds`,
has the state and the view, and `birds-start.ot` runs it. Give both in full, once.

## Cover

Open with how this relates to [User interface](ui.md): the same widgets, views, keys and
reloading, measured in character cells instead of pixels. Don't teach those again.

Then, in order:

1. The program: the module with the state and view, and the small file that starts it with
   `tui/run`. The startup is separate so that a test can load the view. Run it with `-L .`.
2. Leaving: `Ctrl+C` does nothing until the program gives it an action. What `tui/quit!`
   returns. What a second `Ctrl+C` does in a program that is stuck.
3. Text with styles, and why to prefer the named colors.
4. The text area: Return submits, how to start a new line, Emacs's keys.
5. A list that scrolls and follows its end, and keys to scroll it.
6. Messages from other threads with `:on-message`. The screen is drawn again after each. Link
   to [Concurrency](../guide/concurrency.md).
7. Changing it while it runs, with `--dev` and `tools/otium-dev load`. An error in the view
   shows on the screen. Link to [Live programming](../guide/live-programming.md).
8. Testing with `tui/snapshot`, which returns the rows of the screen as text. Link to
   [Testing](../guide/testing.md).

Say that what the program prints appears after it ends, and that taking the mouse stops most
terminals from selecting text, with the option that turns it off. Leave out writing new widgets
and how the screen is drawn.

Never call `tui/run` to check an example, since there is no terminal. Check the view with
`tui/snapshot` and events sent to its tree.
