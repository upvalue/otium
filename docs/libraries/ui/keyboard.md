# ✨ Keyboard and focus

The packing list from [User interface](../ui.md) and [Layout and
text](layout.md) still expects a mouse click to start typing and a click on each
button to mark items packed. [otium.ui](/reference/otium.ui/) manages keyboard
focus, button activation, shortcuts, and modal dialogs so an interface works
from the keyboard alone.

Keep `packing-window.ot` running and run `tools/otium-dev load packing.ot` after
each edit.

## Focus, Tab, and disabling widgets

At most one mounted widget in a window holds keyboard focus at a time. Typed
text and key presses go to that widget first.

Among the built-in widgets, [`ui/text-field`](/reference/otium.ui/#text-field)
and [`ui/button`](/reference/otium.ui/#button) are focusable by default; labels,
icons, rows, columns, and scroll containers are not. Pressing `Tab` moves focus
to the next focusable widget in tree order, wrapping back to the first widget
after the last one. `Shift+Tab` moves backward.

When a button has focus, pressing `Return` or `Space` activates it. Holding the
key down shows the button's pressed state, and releasing the key fires
`:on-press`.

When the window first opens, nothing has focus until the user clicks or presses
`Tab`. Adding `:autofocus #t` to a widget tells `otium.ui` to focus it as soon
as it mounts, as long as nothing else already has focus. Put `:autofocus #t` on
the `:draft` text field so typing starts immediately when the window opens.

Passing `:disabled #t` turns a widget off. A disabled widget ignores pointer and
keyboard events, draws in a muted style, and is skipped by `Tab` and
`Shift+Tab`. If a widget loses its enabled state while focused, focus clears.
Setting `:disabled #t` on a container disables every widget inside it.

In `entry-row`, disabling the Add button while `:draft` is blank keeps `Tab`
moving straight from the text field to the first item's Pack button until there
is text to add:

```otium
(def (entry-row)
  (ui/row {:gap 8}
          (ui/text-field {:key :draft
                          :autofocus #t
                          :value (state :draft)
                          :placeholder "Add an item"
                          :grow 1
                          :on-change (fn (text) (put! state :draft text))
                          :on-submit (fn (_) (add-item!))})
          (ui/button {:key :add
                      :style :accent
                      :disabled (equal? (string-trim (state :draft)) "")
                      :on-press (fn () (add-item!))}
                     "Add")))
```

## Shortcuts with `:keymap` and `:on-action`

Shortcuts use two options on any widget or container:

- `:keymap` is a table that maps key strings to action names, usually keywords.
- `:on-action` is a function that receives the action name, performs the work,
  and returns `:handled` when it handled the action. Returning `nil` lets the
  key continue to enclosing widgets.

Keeping the key table separate from the action handler lets several keys trigger
the same action without duplicating handler code. On Linux and Windows, clearing
packed items fits `Ctrl+K`; on macOS, users expect `Command+K`. Both entries in
`:keymap` point to `:clear-packed`, and `:on-action` only deals with the action
name. Separating the two also keeps bindings as plain data that can be changed
or shared without rewriting the handler.

Key strings write modifiers first in a fixed order, joined by `+`, followed by
the key name:

1. `Ctrl+`
2. `Alt+`
3. `Meta+` (`Command` on macOS, `Super` or `Windows` elsewhere)
4. `Shift+`

Single letter keys are uppercase, as in `"Ctrl+K"`, `"Meta+K"`, and
`"Ctrl+Shift+Z"`. Named keys use their SDL names, such as `"Return"`, `"Space"`,
`"Tab"`, `"Shift+Tab"`, `"Escape"`, `"Backspace"`, `"Left"`, and `"Right"`.

When `:on-action` returns `:handled`, the key press stops there. If a text field
has focus when a shortcut fires, `otium.ui` drops the matching text input so the
shortcut key is not typed into the field.

Add `clear-packed!` and `handle-action` to `packing.ot`:

```otium
(def (clear-packed!)
  (put! state :items (filter (fn (item) (not (item :packed?))) (state :items))))

(def (handle-action action)
  (case action
    ((:clear-packed) (clear-packed!) :handled)
    (else nil)))
```

Then attach `:keymap` and `:on-action` to the outer
[`ui/column`](/reference/otium.ui/#column) in `view`:

```otium
(def (view)
  (ui/column {:grow 1
              :padding 20
              :gap 12
              :keymap {"Ctrl+K" :clear-packed
                       "Meta+K" :clear-packed}
              :on-action (fn (action) (handle-action action))}
             (ui/row {:gap 8 :align-items :center}
                     (ui/label {:size 24 :weight 700 :grow 1} "Packing list")
                     (ui/label {:font :mono :size 14 :color :muted :wrap #f}
                               (str (remaining-count) " left to pack")))
             (entry-row)
             (ui/scroll {:key :items :grow 1 :gap 8}
                        (map item-row (state :items)))))
```

Wrapping `(handle-action action)` in `(fn (action) ...)` keeps reloads live, so
redefining `handle-action` takes effect immediately.

## Where a key goes

When a key goes down, `otium.ui` handles `Tab` and `Shift+Tab` for focus
movement and `Return` or `Space` when a button has focus. Every other key starts
at the focused widget and walks outward through its parent containers up to the
root. If nothing has focus, it checks the top-level children of the tree.

At each enabled node along that path, `otium.ui` looks up the key in `:keymap`
and calls `:on-action`. The first handler that returns `:handled` wins and stops
the search. If no action handles the key, the raw key event walks the same path
to each widget's own event handler, which is how `ui/text-field` handles arrow
keys, `Backspace`, and `Return`.

Because keys travel from the focused widget outward, where you place a `:keymap`
decides where its shortcuts work:

- Putting `"Ctrl+K"` and `"Meta+K"` on the outer `ui/column` in `view` makes
  `:clear-packed` work from anywhere in the window, whether focus is in the text
  field, on Add, or on a Pack button.
- Putting a shortcut on one widget limits it to when focus is on or inside that
  widget. For example, binding `"Escape"` on `:draft` clears the draft only
  while the text field has focus, without affecting `"Escape"` elsewhere:

```otium
(ui/text-field {:key :draft
                :autofocus #t
                :value (state :draft)
                :placeholder "Add an item"
                :grow 1
                :keymap {"Escape" :clear-draft}
                :on-action (fn (action)
                             (when (eq? action :clear-draft)
                               (put! state :draft "")
                               :handled))
                :on-change (fn (text) (put! state :draft text))
                :on-submit (fn (_) (add-item!))})
```

If an inner widget and an outer container bind the same key, the inner widget
runs first. Returning `:handled` keeps the outer container from seeing it;
returning `nil` lets the key keep bubbling out.

## Modal dialogs and overlays

Sometimes an action needs confirmation before it runs, and while the prompt is
open the user should not be able to tab into the main list or trigger
background shortcuts. Two options work together for this:

- `:overlay #t` takes a container out of its parent's normal row or column flow
  and sizes it to cover the parent, painted on top of earlier siblings.
- `:modal #t` traps the keyboard inside that subtree while it is mounted. `Tab`
  and `Shift+Tab` cycle only through focusable widgets inside the modal, and key
  bubbling stops at the modal node so shortcuts on the view underneath cannot
  fire.

Here is a short confirmation dialog for clearing packed items:

```otium
(def (confirm-clear-dialog on-confirm on-cancel)
  (ui/column {:key :confirm-clear
              :overlay #t
              :modal #t
              :padding 24
              :background 0x101827cc
              :align-items :center
              :keymap {"Escape" :cancel}
              :on-action (fn (action)
                           (when (eq? action :cancel)
                             (on-cancel)
                             :handled))}
             (ui/column {:padding 20
                         :gap 12
                         :radius 10
                         :background :surface}
                        (ui/label {:size 18 :weight 600} "Clear packed items?")
                        (ui/label {:color :muted}
                                  "Packed items will be removed from the list.")
                        (ui/row {:gap 8}
                                (ui/button {:key :cancel
                                            :focus #t
                                            :on-press on-cancel}
                                           "Cancel")
                                (ui/button {:key :confirm
                                            :style :accent
                                            :on-press on-confirm}
                                           "Clear")))))
```

Notice `:focus #t` on the Cancel button rather than `:autofocus #t`. Because
`:autofocus #t` only claims focus when nothing else has it, `:focus #t` is what
moves focus into the dialog when another widget in the main view was already
focused.

To show the dialog before clearing, store a `:confirming?` flag in `state`, set
it to `#t` in `handle-action`, and render `(when (state :confirming?)
(confirm-clear-dialog ...))` as the last child of the outer `ui/column` in
`view`. Pressing `Tab` cycles between Cancel and Clear, pressing `Escape` closes
the dialog, and pressing `Ctrl+K` while the dialog is open stops at the modal
instead of reaching the outer column again.

For the rest of this guide, we will keep the confirmation dialog out of
`packing.ot` so `Ctrl+K` and `Command+K` clear packed items directly.

## Complete `packing.ot`

Here is the finished `packing.ot`, with the layout from [Layout and
text](layout.md) plus focus and shortcuts. `packing-window.ot` stays as it was.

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

(def (clear-packed!)
  (put! state :items (filter (fn (item) (not (item :packed?))) (state :items))))

(def (handle-action action)
  (case action
    ((:clear-packed) (clear-packed!) :handled)
    (else nil)))

(def (entry-row)
  (ui/row {:gap 8}
          (ui/text-field {:key :draft
                          :autofocus #t
                          :value (state :draft)
                          :placeholder "Add an item"
                          :grow 1
                          :on-change (fn (text) (put! state :draft text))
                          :on-submit (fn (_) (add-item!))})
          (ui/button {:key :add
                      :style :accent
                      :disabled (equal? (string-trim (state :draft)) "")
                      :on-press (fn () (add-item!))}
                     "Add")))

(def (item-row item)
  (ui/row {:key (item :id)
           :gap 8
           :padding-x 12
           :padding-y 8
           :radius 8
           :background :surface
           :align-items :center}
          (ui/icon {:name :caret-right
                    :size 14
                    :color (if (item :packed?) :muted :accent)})
          (ui/label {:grow 1
                     :color (if (item :packed?) :muted :text)}
                    (item :name))
          (ui/button {:key :pack
                      :on-press (fn () (toggle-packed! item))}
                     (if (item :packed?) "Packed" "Pack"))))

(def (view)
  (ui/column {:grow 1
              :padding 20
              :gap 12
              :keymap {"Ctrl+K" :clear-packed
                       "Meta+K" :clear-packed}
              :on-action (fn (action) (handle-action action))}
             (ui/row {:gap 8 :align-items :center}
                     (ui/label {:size 24 :weight 700 :grow 1} "Packing list")
                     (ui/label {:font :mono :size 14 :color :muted :wrap #f}
                               (str (remaining-count) " left to pack")))
             (entry-row)
             (ui/scroll {:key :items :grow 1 :gap 8}
                        (map item-row (state :items)))))
```

Next: [Widgets with state](widgets.md).

<!-- generated from keyboard.md.spec sha256:571b40b88dc4745ba558e9bf1bfe6bca138873d52e9629cdbd04064df37b5e8c -->
