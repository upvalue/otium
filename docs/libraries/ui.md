# ✨ User interface

A user interface in Otium keeps its data in ordinary values such as tables and
arrays. You write a function that takes that data and returns a description of
what the screen should show. When the data changes,
[otium.ui](/reference/otium.ui/) calls your function again, compares the new
description with what is already on screen, and updates only what changed.

This guide builds one small program across six pages: a packing list for a trip,
with a text field to add items, a row for each item to mark it packed, and a
count of what is left.

- [Layout and text](ui/layout.md) arranges widgets and formats text.
- [Keyboard and focus](ui/keyboard.md) adds keyboard shortcuts and focus
  control.
- [Widgets with state](ui/widgets.md) defines custom widgets that keep their own
  state.
- [Drawing and events](ui/drawing.md) paints custom graphics and handles raw
  input.
- [Testing an interface](ui/testing.md) tests views and interaction without
  opening a window.

[Terminal interface](tui.md) uses the same widgets in a terminal. To build Otium
with window support, see [How to run](../how-to-run.md).

## The smallest window

A UI program has three pieces:

- A widget is a building block on screen, such as a
  [`label`](/reference/otium.ui/#label), a
  [`button`](/reference/otium.ui/#button), or a
  [`column`](/reference/otium.ui/#column) that stacks other widgets. Calling
  `(ui/label ...)` returns a plain description, not a live on-screen object; the
  library mounts and updates the live instances from those descriptions.
- A view is a function of no arguments that returns the widget description for
  the whole window.
- A window, opened with [ext.ui.window](/reference/ext.ui.window/), hosts a
  view, delivers pointer and keyboard events to it, and paints it on screen.

Keep the view and the window in two files. That way you can reload the view
while the program runs, or run tests against it, without opening a second
window.

Put the view in `packing.ot`:

```otium
(ns packing
  (:require (otium.ui :as ui)))

(def (view)
  (ui/column {:padding 20}
             (ui/label {:size 24} "Packing list")))
```

Put the window launcher in `packing-window.ot`:

```otium
(require packing)
(require otium.ui :as ui)
(require ext.ui.window :as window)

(def w
  (window/open {:title "Packing list"
                :width 480
                :height 420
                :render-on-demand? #t}))

(ui/set-view! w (fn () (packing/view)))
(window/run)
```

[`window/open`](/reference/ext.ui.window/#open) creates the window,
[`ui/set-view!`](/reference/otium.ui/#set-view!) installs the view function, and
[`window/run`](/reference/ext.ui.window/#run) starts the event loop until the
window closes. Wrapping `(packing/view)` in `(fn () ...)` ensures that when you
redefine `packing/view` later, the window calls the new version on the next
frame.

Save both files in the top directory of the Otium repository, where `./otium` is,
and start the program from there:

```sh
./otium --dev -L . packing-window.ot
```

`-L .` adds the current directory to the module load path so `(require packing)`
finds `packing.ot`. `--dev` starts the development server so you can load edited
files into the running window.

## Changing it while it runs

Leave the window open and edit `view` in `packing.ot` to add a second label:

```otium
(def (view)
  (ui/column {:padding 20 :gap 12}
             (ui/label {:size 24} "Packing list")
             (ui/label {:color :muted} "Nothing packed yet.")))
```

In a second terminal, load the updated file into the running process:

```sh
tools/otium-dev load packing.ot
```

The window redraws immediately with the new line.

If your edited `view` raises an error when the window tries to draw, the window
stays open showing the last good frame and prints the error in the terminal
where `packing-window.ot` is running. You can also inspect recent frame errors
from the second terminal with `tools/otium-dev events`. Fix `packing.ot` and
load it again to recover.

Leave `packing-window.ot` running for the rest of this page, and run
`tools/otium-dev load packing.ot` after each change. See [Live
programming](../guide/live-programming.md) for more on working against a running
process.

## Data and a view of it

Store the packing list in a table called `state` at the top of `packing.ot`,
with a counter for new item IDs, the current draft text for the input field, and
an array of item tables:

```otium
(defonce state
  {:next-id 3
   :draft ""
   :items [{:id 1 :name "Passport" :packed? #f}
           {:id 2 :name "Rain jacket" :packed? #f}]})

(def (remaining-count)
  (for ((item :in (state :items))
        (n :sum 1 :when (not (item :packed?))))
    => n))

(def (view)
  (ui/column {:padding 20 :gap 12}
             (ui/label {:size 24} "Packing list")
             (ui/label {:color :muted} (str (remaining-count) " left to pack"))))
```

`state` uses [`defonce`](/reference/otium.core/#defonce) instead of `def`. When
you reload `packing.ot`, every `def` replaces its binding, so `remaining-count`
and `view` pick up your edits. `defonce` skips its initializer if `state` is
already defined, so items you add while the window is open survive reloads.

Load `packing.ot` and the subtitle changes to "2 left to pack".

## Input

Add a text field and a button to append new items. A
[`text-field`](/reference/otium.ui/#text-field) displays whatever string you
pass as `:value` and calls `:on-change` with the new string as you type.
Pressing Return calls `:on-submit`. A `button` calls `:on-press` when clicked or
activated from the keyboard.

Add `add-item!` and `entry-row` to `packing.ot`:

```otium
(def (add-item!)
  (let ((name (string-trim (state :draft))))
    (unless (equal? name "")
      (let ((id (state :next-id)))
        (push! (state :items) {:id id :name name :packed? #f})
        (put! state :next-id (+ id 1))
        (put! state :draft "")))))

(def (entry-row)
  (ui/row {:gap 8}
          (ui/text-field {:key :draft
                          :value (state :draft)
                          :placeholder "Add an item"
                          :grow 1
                          :on-change (fn (text) (put! state :draft text))
                          :on-submit (fn (_) (add-item!))})
          (ui/button {:key :add
                      :style :accent
                      :on-press (fn () (add-item!))}
                     "Add")))
```

[`ui/row`](/reference/otium.ui/#row) places the field and button side by side,
and `:grow 1` lets the field take the remaining horizontal space. Each callback
calls `(add-item!)` inside a `fn` so reloading `add-item!` takes effect without
remounting the widgets.

Include `(entry-row)` in `view`:

```otium
(def (view)
  (ui/column {:padding 20 :gap 12}
             (ui/label {:size 24} "Packing list")
             (ui/label {:color :muted} (str (remaining-count) " left to pack"))
             (entry-row)))
```

Load `packing.ot`. Type an item name and press Return or click Add; the count
goes up and the field clears.

## A row for each item

Now display every item in `(state :items)` with a button to mark it packed or
unpack it. Add `toggle-packed!` and `item-row`:

```otium
(def (toggle-packed! item)
  (put! item :packed? (not (item :packed?))))

(def (item-row item)
  (ui/row {:key (item :id) :gap 8 :align-items :center}
          (ui/label {:grow 1
                     :color (if (item :packed?) :muted :text)}
                    (item :name))
          (ui/button {:key :pack
                      :on-press (fn () (toggle-packed! item))}
                     (if (item :packed?) "Packed" "Pack"))))
```

Pass `(map item-row (state :items))` as a child of the column in `view`.
Container widgets flatten lists and arrays of child descriptions, so `map` works
directly inside `ui/column`:

```otium
(def (view)
  (ui/column {:padding 20 :gap 12}
             (ui/label {:size 24} "Packing list")
             (ui/label {:color :muted} (str (remaining-count) " left to pack"))
             (entry-row)
             (map item-row (state :items))))
```

Each row carries `:key (item :id)`. When `otium.ui` compares the new description
with the mounted tree, it matches unkeyed siblings by their index in the parent.
If an item is removed, inserted near the top, or reordered, positional matching
pairs existing mounted widgets with different items, which can move keyboard
focus or widget state such as a text cursor onto the wrong row. Giving each row
a stable key ties the mounted row to its item across updates.

Keys only need to be unique among siblings, so every row can use `:key :pack`
for its button without colliding with other rows.

## When the window draws again

When you type in the field or click Pack, `window/run` delivers the event to the
mounted widget, and your callback updates `state`. Because the widget handled
the event, the window marks itself dirty, calls `(packing/view)` again,
reconciles the mounted tree, lays out any changed sizes, and paints the new
frame.

Because `packing-window.ot` opened the window with `:render-on-demand? #t`, the
window stays idle when nothing happens. It redraws automatically on handled
input, focus changes, resizes, visibility changes, and `--dev` loads or
evaluations. Leaving `:render-on-demand?` out makes the window redraw
continuously on every pass of the event loop, which suits animations rather than
form-style interfaces.

If something outside input changes `state`, such as a background thread
finishing a request or a timer firing, the window has no way to know the data
changed. Mark open windows dirty with
[`ui/invalidate!`](/reference/otium.ui/#invalidate!) and
[`ui/windows`](/reference/otium.ui/#windows), and call
[`ui/wake!`](/reference/otium.ui/#wake!) so the event loop wakes up immediately
instead of waiting for the next poll:

```otium
(for-each ui/invalidate! (ui/windows))
(ui/wake!)
```

## Complete `packing.ot`

Here is `packing.ot` in full, ready for the next page on [Layout and
text](ui/layout.md):

```otium
(ns packing
  (:require (otium.ui :as ui)))

(defonce state
  {:next-id 3
   :draft ""
   :items [{:id 1 :name "Passport" :packed? #f}
           {:id 2 :name "Rain jacket" :packed? #f}]})

(def (remaining-count)
  (for ((item :in (state :items))
        (n :sum 1 :when (not (item :packed?))))
    => n))

(def (add-item!)
  (let ((name (string-trim (state :draft))))
    (unless (equal? name "")
      (let ((id (state :next-id)))
        (push! (state :items) {:id id :name name :packed? #f})
        (put! state :next-id (+ id 1))
        (put! state :draft "")))))

(def (toggle-packed! item)
  (put! item :packed? (not (item :packed?))))

(def (entry-row)
  (ui/row {:gap 8}
          (ui/text-field {:key :draft
                          :value (state :draft)
                          :placeholder "Add an item"
                          :grow 1
                          :on-change (fn (text) (put! state :draft text))
                          :on-submit (fn (_) (add-item!))})
          (ui/button {:key :add
                      :style :accent
                      :on-press (fn () (add-item!))}
                     "Add")))

(def (item-row item)
  (ui/row {:key (item :id) :gap 8 :align-items :center}
          (ui/label {:grow 1
                     :color (if (item :packed?) :muted :text)}
                    (item :name))
          (ui/button {:key :pack
                      :on-press (fn () (toggle-packed! item))}
                     (if (item :packed?) "Packed" "Pack"))))

(def (view)
  (ui/column {:padding 20 :gap 12}
             (ui/label {:size 24} "Packing list")
             (ui/label {:color :muted} (str (remaining-count) " left to pack"))
             (entry-row)
             (map item-row (state :items))))
```

<!-- generated from ui.md.spec sha256:19f009d53f2e0ab37dfa3d160da1deb99f265814473161d8efbfd885e090bb8d -->
