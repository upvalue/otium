# ✨ Terminal interface

[otium.tui](/reference/otium.tui/) runs [otium.ui](/reference/otium.ui/) views
in a terminal. It uses the same widgets, view functions, reconciliation, focus,
keymaps, and live reloading covered in [User interface](ui.md), measured in
character cells instead of pixels. Options that only apply to pixels, such as
font sizes, are ignored, and `tui/text-area` takes the place of `ui/text-field`.

This guide builds a birdwatcher's sighting log: a count at the top, a scrolling
list of sightings in the middle, and a field at the bottom to add a bird. A
second observer's sighting arrives as a message from another thread while you
are typing.

## The program

Put the state and view in `birds.ot`, and the code that takes over the terminal
in `birds-start.ot`. Keeping startup in a second file lets tests load `birds`
without opening a terminal.

Save the view module as `birds.ot`:

```otium
(ns birds
  (:require (otium.ui :as ui)
            (otium.tui :as tui)))

(defonce state
  {:next-id 3
   :draft ""
   :sightings [{:id 1 :bird "Wren" :observer "me"}
               {:id 2 :bird "Robin" :observer "me"}]})

(def (add-sighting! bird observer)
  (let ((name (string-trim bird)))
    (unless (equal? name "")
      (let ((id (state :next-id)))
        (push! (state :sightings) {:id id :bird name :observer observer})
        (put! state :next-id (+ id 1))))))

(def (submit! text)
  (add-sighting! text "me")
  (put! state :draft ""))

(def (handle-message! message)
  (match message
    ({:bird bird :observer observer} (add-sighting! bird observer))
    (_ nil)))

(def (act! action)
  (case action
    ((:quit) (tui/quit! (length (state :sightings))))
    ((:page-up) (tui/scroll-page! :list -1))
    ((:page-down) (tui/scroll-page! :list 1))
    ((:line-up) (tui/scroll-by! :list -1))
    ((:line-down) (tui/scroll-by! :list 1)))
  :handled)

(def (sighting-row item)
  (tui/text {:key (item :id)}
            [[(item :bird) (tui/style :bold)]
             " "
             [(str "(" (item :observer) ")") (tui/style :dim)]]))

(def (view)
  (ui/column {:grow 1
              :keymap {"Ctrl+C" :quit
                       "PageUp" :page-up
                       "PageDown" :page-down
                       "Alt+Up" :line-up
                       "Alt+Down" :line-down}
              :on-action (fn (action) (act! action))}
             (tui/text {}
                       [["Sightings: " (tui/style :bold :cyan)]
                        (str (length (state :sightings)))])
             (ui/scroll {:key :list :grow 1 :stick-to-bottom #t}
                        (map sighting-row (state :sightings)))
             (tui/text-area {:key :draft
                             :autofocus #t
                             :placeholder "Add a bird..."
                             :max-rows 4
                             :value (state :draft)
                             :on-change (fn (text) (put! state :draft text))
                             :on-submit (fn (text) (submit! text))})))
```

Save the launcher as `birds-start.ot`:

```otium
(require birds)
(require otium.thread :as thread)
(require otium.tui :as tui)

(let ((main (thread/self)))
  (thread/daemon!
   (thread/spawn (fn ()
                   (thread/sleep 3)
                   (thread/send main {:bird "Kingfisher" :observer "Sam"})))))

(let ((total (tui/run {:view (fn () (birds/view))
                       :on-message (fn (msg) (birds/handle-message! msg))})))
  (println (str "Recorded " total " sightings.")))
```

Save both files in the top directory of the Otium repository, where `./otium` is,
and start the program from there:

```sh
./otium -L . birds-start.ot
```

`-L .` puts the current directory on the load path so `(require birds)` finds
`birds.ot`. [`tui/run`](/reference/otium.tui/#run) switches to the terminal's
alternate screen, delivers keyboard, mouse, and resize events to the view, and
restores the terminal when the program ends.

Anything your program prints to standard output or standard error while
`tui/run` is active is buffered and written out after `tui/run` restores the
terminal.

By default `tui/run` enables mouse reporting (`:mouse? #t`) so clicks and the
scroll wheel reach your widgets. Taking the mouse stops most terminals from
selecting text with a plain drag unless you hold Shift or Option. Pass
`:mouse? #f` to `tui/run` if you want to leave mouse selection to the terminal.

## Leaving

In a terminal program, `Ctrl+C` does nothing on its own. Your view must bind
`"Ctrl+C"` in a `:keymap` and handle the action by calling
[`tui/quit!`](/reference/otium.tui/#quit!).

`tui/quit!` tells `tui/run` to restore the terminal and return. It takes an
optional result value (default `nil`), which becomes the return value of
`tui/run`. In `birds.ot`, `(tui/quit! (length (state :sightings)))` returns the
number of recorded sightings, and `birds-start.ot` prints it once the terminal
is back.

If your code gets stuck in a loop and never processes the first `Ctrl+C`,
pressing `Ctrl+C` a second time interrupts the main thread with an `interrupt`
condition and restores the terminal.

## Text and styles

[`tui/text`](/reference/otium.tui/#text) displays wrapped text whose parts can
have different styles. Its second argument is either a string or an array of
plain strings and `[string style]` spans, as in `sighting-row`:

```otium
(tui/text {:key (item :id)}
          [[(item :bird) (tui/style :bold)]
           " "
           [(str "(" (item :observer) ")") (tui/style :dim)]])
```

Build styles with [`tui/style`](/reference/otium.tui/#style). Pass any
combination of attributes (`:bold`, `:dim`, `:italic`, `:underline`,
`:reverse`), a foreground color, and a background color after `:on`:

```otium
(tui/style :bold :cyan)
(tui/style :white :on :red)
```

Colors can be a `0xRRGGBB` integer or one of the nine named palette colors:
`:black`, `:red`, `:green`, `:yellow`, `:blue`, `:magenta`, `:cyan`, `:white`,
and `:gray`. Prefer the named colors over fixed RGB values. They follow the
user's terminal theme, so text stays readable on both light and dark
backgrounds.

## The text area

[`tui/text-area`](/reference/otium.tui/#text-area) is a multi-line input field
that grows with its content up to `:max-rows` (default 10). Its `:value` comes
from your state, `:on-change` updates your state on every edit, and `Return`
calls `:on-submit` with the current text.

To insert a newline without submitting, press `Shift+Return`, `Alt+Return`, or
`Ctrl+J`. Pasted text with line breaks also inserts newlines instead of
submitting.

Other editing keys follow Emacs:

- `Ctrl+A` and `Ctrl+E` move to the start and end of a line; `Ctrl+F`, `Ctrl+B`,
  `Alt+F`, and `Alt+B` move by character and word.
- `Ctrl+K`, `Ctrl+U`, and `Ctrl+W` kill text; `Ctrl+Y` yanks it back; `Ctrl+/`
  undoes.
- Pressing `Escape` and then a key acts like `Alt` with that key, which helps in
  terminals that do not send `Alt` chords directly.

## A scrolling list

[`ui/scroll`](/reference/otium.ui/#scroll) clips its children to the space it
gets from `:grow 1` and scrolls vertically when they overflow:

```otium
(ui/scroll {:key :list :grow 1 :stick-to-bottom #t}
           (map sighting-row (state :sightings)))
```

With `:stick-to-bottom #t`, the list follows its end as new sightings arrive. If
you scroll up to read earlier entries, it stays where you put it until you
scroll back to the bottom.

Give the scroll container a `:key` so your keymap actions can move it from the
keyboard with [`tui/scroll-page!`](/reference/otium.tui/#scroll-page!) and
[`tui/scroll-by!`](/reference/otium.tui/#scroll-by!). Both take the scroll
widget's key and a signed count (negative scrolls up, positive scrolls down):

- `(tui/scroll-page! :list -1)` moves up one viewport height minus a line.
- `(tui/scroll-by! :list 1)` moves down one line.

## Messages from other threads

`tui/run` runs its event loop on the thread that called it. Another thread can
send work or updates to that thread with
[`thread/send`](/reference/otium.thread/#send) using the
[`thread/self`](/reference/otium.thread/#self) value captured before `tui/run`
starts. Pass an `:on-message` callback to `tui/run` to handle those messages.
After each message, `tui/run` draws a new frame automatically.

In `birds-start.ot`, a background thread created with
[`thread/spawn`](/reference/otium.thread/#spawn) and marked with
[`thread/daemon!`](/reference/otium.thread/#daemon!) waits three seconds and
sends `{:bird "Kingfisher" :observer "Sam"}` to `main`. `birds/handle-message!`
appends the new sighting to `(state :sightings)` and leaves `(state :draft)`
alone, so the sighting appears in the list without disturbing whatever you are
typing.

See [Concurrency](../guide/concurrency.md) for more on green threads, mailboxes,
and daemon threads.

## Changing it while it runs

Start the program with `--dev` to edit it without restarting:

```sh
./otium --dev -L . birds-start.ot
```

Edit `birds.ot` (for example, change the header color or the row layout) and
load it into the running process from a second terminal:

```sh
tools/otium-dev load birds.ot
```

The screen updates on the next frame. Because `state` is defined with `defonce`,
your sightings and whatever is currently in the input field survive the reload.

If an edit introduces an error in `view`, `tui/run` keeps running and shows the
error message in white on red along the bottom of the screen. Fix `birds.ot` and
load it again to recover. See [Live programming](../guide/live-programming.md)
for more on working with a running process.

## Testing without a terminal

Because `birds.ot` does not call `tui/run`, you can test it directly with
[otium.test](/reference/otium.test/) and
[`tui/snapshot`](/reference/otium.tui/#snapshot). `tui/snapshot` lays out and
draws a tree built with [`ui/root`](/reference/otium.ui/#root) and
[`ui/reconcile!`](/reference/otium.ui/#reconcile!) at a given column and row
count, and returns an array of strings, one per row, with trailing spaces
trimmed.

Send keyboard events to the tree with `events/keyboard!` from `otium.ui.input`
and reconcile after state changes:

```otium
(require birds)
(require otium.test :refer (check report))
(require otium.ui :as ui)
(require otium.ui.input :as events)
(require otium.tui :as tui)

(def tree (ui/root))

(def (render)
  (ui/reconcile! tree [(birds/view)])
  (tui/snapshot tree 24 6))

(check "initial screen"
       ["Sightings: 2"
        "Wren (me)"
        "Robin (me)"
        ""
        ""
        "Add a bird..."]
       (render))

;; Type part of a bird name.
(events/keyboard! tree {:kind :text-input :text "Her"})

;; A second observer's sighting arrives as a message.
(birds/handle-message! {:bird "Kingfisher" :observer "Sam"})

(check "message adds sighting without disturbing draft"
       ["Sightings: 3"
        "Wren (me)"
        "Robin (me)"
        "Kingfisher (Sam)"
        ""
        "Her"]
       (render))

;; Finish typing and submit with Return.
(events/keyboard! tree {:kind :text-input :text "on"})
(events/keyboard! tree {:kind :key-down :key "Return"})

(check "submit adds sighting and clears draft"
       ["Sightings: 4"
        "Wren (me)"
        "Robin (me)"
        "Kingfisher (Sam)"
        "Heron (me)"
        "Add a bird..."]
       (render))

(report "birds")
```

Run the test with `./otium -L . birds-test.ot`. See
[Testing](../guide/testing.md) for more on organizing checks with `otium.test`.

<!-- generated from tui.md.spec sha256:20ab4630224dc3e5e043acf6ace6c60d024c78de257b7cddeb3f4af9c2b0be0c -->
