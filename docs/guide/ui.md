# ✨ User interface

Building a graphical interface by mutating individual controls by hand gets
tangled quickly as a screen grows. In [otium.ui](/reference/otium.ui/), your
program keeps its data in ordinary Otium values (tables, arrays, strings,
booleans), and a function describes what the window should show for that data.
Each time the screen needs to update, `otium.ui` compares the new description
with the widgets already on screen and changes only what differs.

This guide builds one program across its sections: a packing list for a trip,
with a text field to add items, a row for each item with a button to mark it
packed, and a count of what is left.

## The smallest window

A UI program has three parts:

- A widget is a piece of the interface, such as a text label, a button, or a
  container that holds other widgets. Functions like
  [`ui/label`](/reference/otium.ui/#label) return a description of a widget, not
  a live control on screen.
- A view is a zero-argument function that returns a tree of widget descriptions
  for the current state of your program.
- A window holds the operating-system window and the live widget tree built from
  your view.

Save this as `packing.ot`:

```otium
(require otium.ui :as ui)
(require ext.ui.window :as window)

(def (view)
  (ui/label {} "Packing list"))

(let ((window (window/open {:title "Packing list"
                            :width 480
                            :height 540
                            :render-on-demand? #t})))
  (ui/set-view! window (fn () (view)))
  (defer (window/run) (window/close! window)))
```

[`window/open`](/reference/ext.ui.window/#open) creates the window,
[`ui/set-view!`](/reference/otium.ui/#set-view!) attaches the view function, and
[`window/run`](/reference/ext.ui.window/#run) processes events until the user closes the
last window. Wrapping `window/run` in `defer` ensures
[`window/close!`](/reference/ext.ui.window/#close!) releases the window even if an error
escapes. Passing `(fn () (view))` instead of `view` looks up `view` by name on
each frame, which lets live reloading replace it later.

Build Otium first (see [How to run](../how-to-run.md)), then run the file:

```sh
./otium packing.ot
```

## Data and a view of it

Store the packing list in a top-level table created with
[`defonce`](/reference/otium.core/#defonce). Ordinary `def` reevaluates on
reload, while `defonce` keeps the existing value so your items survive code
changes.

```otium
(defonce state
  {:next-id 3
   :draft ""
   :items [{:id 1 :name "Passport" :packed? #f}
           {:id 2 :name "Rain jacket" :packed? #f}]})

(def (remaining-count)
  (for ((item :in (state :items))
        (n :sum (if (item :packed?) 0 1)))
    => n))
```

Now `view` reads `state` and returns a
[`ui/column`](/reference/otium.ui/#column) containing the title and the count of
unpacked items:

```otium
(def (view)
  (ui/column {}
             (ui/label {} "Packing list")
             (ui/label {} (str (remaining-count) " left to pack"))))
```

`view` only reads data and returns descriptions. It does not touch any existing
widgets directly.

## Input and redrawing

To add items, we need a [`ui/text-field`](/reference/otium.ui/#text-field) for
the new name and a [`ui/button`](/reference/otium.ui/#button) to append it to
`state`.

```otium
(def (add-item!)
  (let ((name (string-trim (state :draft))))
    (unless (equal? name "")
      (let ((id (state :next-id)))
        (push! (state :items) {:id id :name name :packed? #f})
        (put! state :next-id (+ id 1))
        (put! state :draft "")))))
```

Wire the field and button into `view` inside a
[`ui/row`](/reference/otium.ui/#row):

```otium
(ui/row {}
        (ui/text-field {:key :draft
                        :value (state :draft)
                        :placeholder "Add an item"
                        :on-change (fn (text) (put! state :draft text))
                        :on-submit (fn (_) (add-item!))})
        (ui/button {:key :add
                    :on-press add-item!}
                   "Add"))
```

A `TextField` takes the displayed text in `:value`. Each edit calls `:on-change`
with the updated string, and pressing Return calls `:on-submit`. A `Button`
calls `:on-press` when clicked or activated from the keyboard. Passing a string
as a button's child turns it into a centered label.

Because `window/open` was given `:render-on-demand? #t`, the window stays idle until
something marks it dirty. (Without `:render-on-demand? #t`, a window redraws
continuously on every tick of the loop.) When a widget handles a pointer or
keyboard event, `otium.ui` marks the window dirty automatically, calls `view`
again, and reconciles the result with the live tree.

When something other than user input changes `state`, such as a timer or a
background thread from `otium.thread`, the window cannot tell on its own. Call
[`ui/invalidate!`](/reference/otium.ui/#invalidate!) on the window handle to
request a new frame. If the update happens in a green thread, call
[`ui/wake!`](/reference/otium.ui/#wake!) as well so the event loop stops waiting
for the next OS event.

## A row for each item and `:key`

Each item in `(state :items)` becomes a row with its name and a button to toggle
`:packed?`:

```otium
(def (toggle-packed! item)
  (put! item :packed? (not (item :packed?))))

(def (item-row item)
  (ui/row {:key (item :id)}
          (ui/label {} (item :name))
          (ui/button {:on-press (fn () (toggle-packed! item))}
                     (if (item :packed?) "Packed" "Pack"))))
```

Containers accept lists, arrays, and `nil` as children and flatten them
automatically, so `(map item-row (state :items))` drops straight into `view`.

Notice `:key (item :id)` on the row. During reconciliation, `otium.ui` matches
new descriptions against the live widgets from the previous frame. Without a
`:key`, siblings match by position: the first description reuses the first live
widget, the second reuses the second, and so on. If you remove the first item
from the list, positional matching shifts every remaining item onto the wrong
live widget, carrying along any focus, press state, or internal widget state
that belonged to its neighbor.

A `:key` (an integer, string, keyword, or symbol, unique among siblings) ties
each live widget to its item's identity. Removing item 1 retires item 1's row
and keeps item 2's live row intact. Duplicate keys among siblings raise an
error.

## Layout, scrolling, and text style

`ui/column` stacks children vertically and `ui/row` places them side by side.
Both accept layout options:

- `:padding` adds space inside the container's edges (`:padding-x` and
  `:padding-y` set horizontal and vertical padding separately).
- `:gap` sets the space between adjacent children.
- `:grow` gives a child a share of leftover space along its parent's main axis.
  Setting `:grow 1` on the outer column fills the window; setting `:grow 1` on
  the text field or item label lets it stretch while the button beside it keeps
  its natural width.
- `:align-items` aligns children across the other axis (`:stretch`, `:start`,
  `:center`, or `:end`).
- `:background` and `:radius` draw a rounded panel behind a row or column.

Wrap the item rows in [`ui/scroll`](/reference/otium.ui/#scroll) with `:grow 1`
so a long packing list scrolls instead of running past the bottom of the window.
Scroll position is kept on the live `Scroll` widget, so adding or toggling items
does not jump back to the top.

Labels accept `:size` (in logical pixels) and `:color`. Colors can be packed
RGBA hex integers such as `0x67d9c0ff`, or keywords from
[`ui/palette`](/reference/otium.ui/#palette) such as `:text`, `:muted`,
`:surface`, and `:accent`. Buttons also accept `:style` (`:plain` or `:accent`).

```otium
(def (item-row item)
  (ui/row {:key (item :id)
           :gap 12
           :align-items :center
           :padding 10
           :background :surface
           :radius 8}
          (ui/label {:grow 1
                     :color (if (item :packed?) :muted :text)}
                    (item :name))
          (ui/button {:style (if (item :packed?) :plain :accent)
                      :on-press (fn () (toggle-packed! item))}
                     (if (item :packed?) "Packed" "Pack"))))
```

## Keyboard focus and shortcuts

`TextField` and `Button` are focusable by default. `Tab` moves focus forward
through focusable widgets, `Shift+Tab` moves backward, and `:disabled #t` skips
a widget. Pressing `Space` or `Return` activates a focused button. Adding
`:autofocus #t` to the text field gives it focus as soon as the window opens, so
you can start typing immediately.

To add a keyboard shortcut that removes all packed items, attach `:keymap` and
`:on-action` to the outer column:

```otium
(def (clear-packed!)
  (put! state :items (filter (fn (item) (not (item :packed?))) (state :items))))

(def (handle-action action)
  (when (eq? action :clear-packed)
    (clear-packed!)
    :handled))
```

In `view`, pass `:keymap {"Ctrl+K" :clear-packed "Meta+K" :clear-packed}` and
`:on-action handle-action` on the top `ui/column`. Key events start at the
focused widget and walk up through its ancestors. The first matching `:keymap`
entry whose `:on-action` returns `:handled` wins, and `otium.ui` drops any text
character that key would have typed into a text field.

## The complete packing list

Here is the finished `packing.ot`, ready to save and run. The startup block is
guarded by `(defonce started? #f)` so reloading the file later does not open a
second window.

```otium
(require otium.ui :as ui)
(require ext.ui.window :as window)

(defonce state
  {:next-id 3
   :draft ""
   :items [{:id 1 :name "Passport" :packed? #f}
           {:id 2 :name "Rain jacket" :packed? #f}]})

(def (remaining-count)
  (for ((item :in (state :items))
        (n :sum (if (item :packed?) 0 1)))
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

(def (clear-packed!)
  (put! state :items (filter (fn (item) (not (item :packed?))) (state :items))))

(def (handle-action action)
  (when (eq? action :clear-packed)
    (clear-packed!)
    :handled))

(def (item-row item)
  (ui/row {:key (item :id)
           :gap 12
           :align-items :center
           :padding 10
           :background :surface
           :radius 8}
          (ui/label {:grow 1
                     :color (if (item :packed?) :muted :text)}
                    (item :name))
          (ui/button {:style (if (item :packed?) :plain :accent)
                      :on-press (fn () (toggle-packed! item))}
                     (if (item :packed?) "Packed" "Pack"))))

(def (view)
  (ui/column {:grow 1
              :padding 20
              :gap 12
              :keymap {"Ctrl+K" :clear-packed "Meta+K" :clear-packed}
              :on-action handle-action}
             (ui/label {:size 24 :color :text} "Packing list")
             (ui/label {:size 14 :color :muted}
                       (str (remaining-count) " left to pack"))
             (ui/row {:gap 8}
                     (ui/text-field {:key :draft
                                     :autofocus #t
                                     :grow 1
                                     :value (state :draft)
                                     :placeholder "Add an item"
                                     :on-change (fn (text) (put! state :draft text))
                                     :on-submit (fn (_) (add-item!))})
                     (ui/button {:key :add
                                 :style :accent
                                 :on-press add-item!}
                                "Add"))
             (ui/scroll {:grow 1 :gap 8}
                        (map item-row (state :items)))))

(defonce started? #f)

(unless started?
  (set! started? #t)
  (let ((window (window/open {:title "Packing list"
                          :width 480
                          :height 540
                          :render-on-demand? #t})))
    (ui/set-view! window (fn () (view)))
    (defer (window/run) (window/close! window))))
```

## Changing it while it runs

Start the program with the development server enabled:

```sh
./otium --dev packing.ot
```

Add an item or mark one packed in the window. Then edit `view` in `packing.ot`
(for example, change `"Packing list"` to `"Trip packing list"`, or change the
title `:size` to `28`), save the file, and load it into the running process from
another terminal:

```sh
tools/otium-dev load packing.ot
```

The window redraws immediately with the updated view, and your items are still
there: `defonce` preserved `state` and `started?`, `def` replaced `view`, and
the `(fn () (view))` wrapper called the new definition.

A successful `load` only means the file evaluated without error; a bug inside
`view` will not fail until the next frame runs. `otium.ui` catches frame errors
so the window stays open while you fix the code. Check for them after reloading:

```sh
tools/otium-dev events
```

Look for `frame-error` entries in the output. You can also save the current
frame to an image with `tools/otium-dev capture /tmp/packing.png`. See [Live
programming](live-programming.md) for the full set of live-reloading tools.

## A widget of your own with state

Application data belongs in your own structures like `state`, but small
interaction details (such as whether a confirmation prompt is open) fit cleanly
inside a widget. Define a class with `:is`
[`ui/Widget`](/reference/otium.ui/#Widget), mark retained state slots with
`:state #t` (every state slot needs an `:init` value), and specialize
[`ui/build`](/reference/otium.ui/#build) to return its child descriptions.

This `ConfirmButton` requires a second click before running `:on-confirm`:

```otium
(defclass ConfirmButton
  :is ui/Widget
  caption
  confirm-caption
  on-confirm
  (armed? :init #f :state #t))

(defmethod (ui/build (b ConfirmButton))
  (if (b :armed?)
      (ui/row {:gap 8}
              (ui/button {:key :confirm
                          :style :accent
                          :on-press (fn ()
                                      (set! (b :armed?) #f)
                                      ((b :on-confirm)))}
                         (b :confirm-caption))
              (ui/button {:key :cancel
                          :on-press (fn () (set! (b :armed?) #f))}
                         "Cancel"))
      (ui/button {:key :arm
                  :on-press (fn () (set! (b :armed?) #t))}
                 (b :caption))))
```

Create a description of it with [`ui/new`](/reference/otium.ui/#new), giving it
a `:key` so its `armed?` state survives updates:

```otium
(ui/new ConfirmButton
        {:key :clear
         :caption "Clear packed"
         :confirm-caption "Confirm clear"
         :on-confirm clear-packed!})
```

On each reconciliation, `otium.ui` updates the regular property slots
(`caption`, `confirm-caption`, `on-confirm`) from the new description while
leaving `:state #t` slots (`armed?`) untouched. See [Records and
classes](classes.md) for `defclass`, `defmethod`, and generic functions.

## Testing without a window

Requiring `otium.ui` does not open a window or load graphics libraries. You can
mount a view into a headless tree with [`ui/root`](/reference/otium.ui/#root),
update it with [`ui/reconcile!`](/reference/otium.ui/#reconcile!), look up
mounted nodes with [`ui/find-key`](/reference/otium.ui/#find-key), and deliver
synthetic events with [`ui/send!`](/reference/otium.ui/#send!).

If you put the packing list's data and `view` in one module and the `window/open`
startup block in a separate launcher file, a test file can `require` the view
module directly. With `state`, `view`, and `remaining-count` in scope, a test
using [otium.test](/reference/otium.test/) looks like this:

```otium
(require otium.ui :as ui)
(require otium.test :refer (check report))

(def tree (ui/root))
(ui/reconcile! tree (view))

;; Type a new item and press the Add button.
(ui/send! (ui/find-key tree :draft) {:kind :text-input :text "Charger"})
(ui/reconcile! tree (view))
(ui/send! (ui/find-key tree :add) {:kind :press})
(ui/reconcile! tree (view))

(check "item added" 3 (length (state :items)))
(check "draft cleared" "" (state :draft))

;; Press the Pack button on item 1.
(def row-1 (ui/find-key tree 1))
(ui/send! (get (ui/children row-1) 1) {:kind :press})
(ui/reconcile! tree (view))

(check "remaining count drops" 2 (remaining-count))
(report "packing list")
```

[`ui/children`](/reference/otium.ui/#children) returns the array of mounted
child nodes inside a container. See [Testing](testing.md) for writing and
running test suites, and the [otium.ui](/reference/otium.ui/) reference for the
full widget and lifecycle API.

<!-- generated from ui.md.spec sha256:f0edc06a445585c88126ba80a554120b015ce27097268cc767270bf604d61471 -->
