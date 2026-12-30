# ✨ Widgets with state

In `packing.ot` from [User interface](../ui.md) and [Keyboard and
focus](keyboard.md), `entry-row` and `item-row` are plain functions that take
data and return widget descriptions. A function is the right first choice for
almost every reusable piece of a view: it has no extra machinery and reloads
cleanly.

What a function cannot do is remember something of its own, such as whether a
dropdown menu is open, which tab is selected, or whether a button is waiting
for a second click to confirm. You could store that flag in `state`, as the
modal dialog example in [Keyboard and focus](keyboard.md) did, but temporary
interface bookkeeping does not belong in the program's data. Once you put two
confirmation buttons or two collapsible sections on screen, each one needs its
own key in `state` and code to clean it up when it disappears.

When a piece of the interface needs private state that lives and dies with what
is on screen, define a widget class in [otium.ui](/reference/otium.ui/).

Keep `packing-window.ot` running and run `tools/otium-dev load packing.ot`
after each edit.

## `ConfirmButton`: properties, state, and `ui/build`

A custom widget is a class declared with
[`defclass`](/reference/otium.core/#defclass) under
[`ui/Widget`](/reference/otium.ui/#Widget). Its slots fall into two kinds:

- Properties are ordinary slots whose values come from the view description on
  every update. A bare slot name is required; a slot with `:init` is optional
  and falls back to its default whenever the view omits it.
- State slots carry `:state #t` and an `:init` expression. Their initializer
  runs once when the widget mounts, and their values stay on the live widget
  across redraws. Passing a state slot in the options table from the view is an
  error.

Here is `ConfirmButton`, a button that asks for a second click before running
an action such as `clear-packed!`:

```otium
(defclass ConfirmButton
  :is ui/Widget
  label
  (confirm-label :init "Confirm?")
  (on-confirm :init nil)
  (confirming? :init #f :state #t))
```

A widget that composes other widgets defines a
[`defmethod`](/reference/otium.core/#defmethod) on
[`ui/build`](/reference/otium.ui/#build). `otium.ui` calls `ui/build` with the
live widget instance whenever it reconciles the tree, and mounts whatever
description `ui/build` returns inside the widget:

```otium
(defmethod (ui/build (w ConfirmButton))
  (if (w :confirming?)
      (ui/row {:gap 8}
              (ui/button {:key :cancel
                          :on-press (fn () (set! (w :confirming?) #f))}
                         "Cancel")
              (ui/button {:key :confirm
                          :style :accent
                          :on-press (fn ()
                                      (set! (w :confirming?) #f)
                                      (when (w :on-confirm) ((w :on-confirm))))}
                         (w :confirm-label)))
      (ui/button {:key :ask
                  :on-press (fn () (set! (w :confirming?) #t))}
                 (w :label))))
```

When `confirming?` is `#f`, `ConfirmButton` builds one button showing
`(w :label)`. Clicking it sets `(w :confirming?)` to `#t`. Because the button
handled the event, `otium.ui` reconciles the view again. The mounted
`ConfirmButton` keeps its `confirming?` value, so `ui/build` now returns the
Cancel and Confirm buttons. Clicking Cancel resets `confirming?` to `#f`;
clicking Confirm resets it and calls `(w :on-confirm)`.

Add a custom widget to a view with [`ui/new`](/reference/otium.ui/#new),
passing the class and a table of properties and standard widget options such as
`:key` or `:disabled`:

```otium
(ui/new ConfirmButton {:key :clear-packed
                       :label "Clear packed"
                       :confirm-label "Clear now?"
                       :on-confirm (fn () (clear-packed!))})
```

Put that in the header row of `view` in `packing.ot`, next to the remaining
count. You can place as many `ConfirmButton` widgets on screen as you like, and
each mounted instance tracks its own `confirming?` slot.

## How long state lasts

A widget's state survives for as long as `otium.ui` matches the new description
to the same mounted widget. Matching checks two things: the widget's class, and
its identity among its siblings (its `:key` when given, or its position in the
parent when unkeyed).

If the view stops returning the widget, puts a different class in that spot, or
gives it a different `:key`, `otium.ui` retires the old widget and drops its
state. When a description appears again later, a fresh instance mounts and runs
its `:state #t` initializers from scratch.

You can change `:key` on purpose when you want a widget to reset. Suppose the
user clicks "Clear packed" so `ConfirmButton` is asking "Clear now?", and then
clicks Pack on an item instead of confirming. Including `(remaining-count)` in
the button's key resets the prompt automatically whenever the list's packed
state changes:

```otium
(ui/new ConfirmButton {:key (str "clear-" (remaining-count))
                       :label "Clear packed"
                       :confirm-label "Clear now?"
                       :on-confirm (fn () (clear-packed!))})
```

Keys must be keywords, symbols, strings, or integers. When `(remaining-count)`
drops from 2 to 1, the key changes from `"clear-2"` to `"clear-1"`, retiring
the open prompt and mounting a fresh `ConfirmButton` with `confirming?` back at
`#f`.

## A widget that holds others

`ConfirmButton` builds all of its own children. Other widgets act as containers
for whatever descriptions the caller passes to `ui/new`, just like `ui/column`
or `ui/scroll`.

Any arguments after the options table in `(ui/new Class opts child ...)` are
passed as the widget's children. While `ui/build` runs for that widget,
`otium.ui` binds the dynamic param
[`ui/building-children`](/reference/otium.ui/#building-children) to that list
of child descriptions. Call `(ui/building-children)` inside `ui/build` to place
them where you want.

Here is a collapsible `Section` widget with a title and its own `collapsed?`
state:

```otium
(defclass Section
  :is ui/Widget
  title
  (collapsed? :init #f :state #t))

(defmethod (ui/build (s Section))
  (ui/column {:gap 8}
             (ui/button {:key :toggle
                         :on-press (fn () (set! (s :collapsed?) (not (s :collapsed?))))}
                        (str (if (s :collapsed?) "+ " "- ") (s :title)))
             (unless (s :collapsed?)
               (ui/column {:key :body :gap 8} (ui/building-children)))))
```

Use `Section` inside `ui/scroll` in `view` to split the packing list into items
left to pack and items already packed:

```otium
(ui/scroll {:key :items :grow 1 :gap 12}
           (ui/new Section {:key :to-pack :title "To pack"}
                   (map item-row (filter (fn (item) (not (item :packed?))) (state :items))))
           (ui/new Section {:key :packed :title "Packed"}
                   (map item-row (filter (fn (item) (item :packed?)) (state :items)))))
```

Container widgets flatten nested lists and arrays, so passing the list from
`(ui/building-children)` straight into `ui/column` works even when the caller
passes the result of `map`. Each section remembers whether it is collapsed
without touching `state`.

## Changing a widget class while the program runs

You can edit a widget class or its `ui/build` method and reload `packing.ot`
with `tools/otium-dev load packing.ot` while `packing-window.ot` stays open.
Existing mounted instances keep their identity and their `:state #t` slot
values.

For example, click "Clear packed" in the running window so `ConfirmButton` is
showing Cancel and "Clear now?". Then add a `cancel-label` property to
`ConfirmButton` and update `ui/build` to read it:

```otium
(defclass ConfirmButton
  :is ui/Widget
  label
  (confirm-label :init "Confirm?")
  (cancel-label :init "Cancel")
  (on-confirm :init nil)
  (confirming? :init #f :state #t))

(defmethod (ui/build (w ConfirmButton))
  (if (w :confirming?)
      (ui/row {:gap 8}
              (ui/button {:key :cancel
                          :on-press (fn () (set! (w :confirming?) #f))}
                         (w :cancel-label))
              (ui/button {:key :confirm
                          :style :accent
                          :on-press (fn ()
                                      (set! (w :confirming?) #f)
                                      (when (w :on-confirm) ((w :on-confirm))))}
                         (w :confirm-label)))
      (ui/button {:key :ask
                  :on-press (fn () (set! (w :confirming?) #t))}
                 (w :label))))
```

Load `packing.ot`. The button stays open in its confirming state, picks up the
new `cancel-label` default, and redraws with the updated `ui/build` method.
Adding a new `:state #t` slot works the same way: mounted instances receive its
`:init` value on the next update while keeping their existing state slots.

See [Records and classes](../../guide/classes.md) for `defclass`, `defmethod`,
and migrating renamed slots with
[`update-instance`](/reference/otium.core/#update-instance).

## Complete `packing.ot`

Here is `packing.ot` with `ConfirmButton` and `Section` in place:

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

(defclass ConfirmButton
  :is ui/Widget
  label
  (confirm-label :init "Confirm?")
  (cancel-label :init "Cancel")
  (on-confirm :init nil)
  (confirming? :init #f :state #t))

(defmethod (ui/build (w ConfirmButton))
  (if (w :confirming?)
      (ui/row {:gap 8}
              (ui/button {:key :cancel
                          :on-press (fn () (set! (w :confirming?) #f))}
                         (w :cancel-label))
              (ui/button {:key :confirm
                          :style :accent
                          :on-press (fn ()
                                      (set! (w :confirming?) #f)
                                      (when (w :on-confirm) ((w :on-confirm))))}
                         (w :confirm-label)))
      (ui/button {:key :ask
                  :on-press (fn () (set! (w :confirming?) #t))}
                 (w :label))))

(defclass Section
  :is ui/Widget
  title
  (collapsed? :init #f :state #t))

(defmethod (ui/build (s Section))
  (ui/column {:gap 8}
             (ui/button {:key :toggle
                         :on-press (fn () (set! (s :collapsed?) (not (s :collapsed?))))}
                        (str (if (s :collapsed?) "+ " "- ") (s :title)))
             (unless (s :collapsed?)
               (ui/column {:key :body :gap 8} (ui/building-children)))))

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
                               (str (remaining-count) " left to pack"))
                     (ui/new ConfirmButton {:key (str "clear-" (remaining-count))
                                            :label "Clear packed"
                                            :confirm-label "Clear now?"
                                            :on-confirm (fn () (clear-packed!))}))
             (entry-row)
             (ui/scroll {:key :items :grow 1 :gap 12}
                        (ui/new Section {:key :to-pack :title "To pack"}
                                (map item-row (filter (fn (item) (not (item :packed?))) (state :items))))
                        (ui/new Section {:key :packed :title "Packed"}
                                (map item-row (filter (fn (item) (item :packed?)) (state :items)))))))
```

For widgets that measure and paint themselves instead of composing existing
ones, continue to [Drawing and events](drawing.md).

<!-- generated from widgets.md.spec sha256:35de75e12b15e9778dfc21d34158f888dfefad4a0879c43782b380aff56fe6f7 -->
