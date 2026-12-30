# ✨ Drawing and events

Most interfaces can be built from rows, columns, labels, icons, buttons, and
text fields, combined into stateful widgets as in [Widgets with
state](widgets.md). Write a custom-drawn widget when no arrangement of existing
widgets looks or behaves as you want, such as a progress bar, a slider, or a
chart.

Custom drawing uses [ext.gfx](/reference/ext.gfx/) and runs in windows opened with
[ext.ui.window](/reference/ext.ui.window/). These widgets do not work in the
terminal interface ([Terminal interface](../tui.md)).

To draw directly, add `ext.gfx` to the `ns` form at the top of `packing.ot`:

```otium
(ns packing
  (:require (otium.ui :as ui)
            (ext.gfx :as gfx)))
```

Keep `packing-window.ot` running and run `tools/otium-dev load packing.ot` after
each edit.

## Measuring and painting: `ProgressBar`

A widget that draws itself is a subclass of
[`ui/Widget`](/reference/otium.ui/#Widget)
with two methods:

- [`ui/measure`](/reference/otium.ui/#measure) receives the widget and a
  `limits` value describing the available space, and returns a
  [`ui/size`](/reference/otium.ui/#size) with the width and height the widget
  wants in logical pixels.
- [`ui/paint`](/reference/otium.ui/#paint) receives the widget, a paint context
  `g`, and the widget's laid-out `bounds`, and records drawing commands with
  `ext.gfx`.

`ProgressBar` displays how much of the packing list is packed, taking a
`:fraction` from `0` to `1`:

```otium
(def (packed-fraction)
  (let ((total (length (state :items))))
    (if (= total 0)
        0
        (/ (- total (remaining-count)) total))))

(defclass ProgressBar
  :is ui/Widget
  (fraction :init 0))

(defmethod (ui/measure (w ProgressBar) limits)
  (ui/size (ui/limit-ref limits :width 200) 10))

(defmethod (ui/paint (w ProgressBar) g bounds)
  (let ((fill-width (* (bounds :width) (clamp (w :fraction) 0 1))))
    (gfx/rect g bounds (ui/color :surface) 5)
    (when (> fill-width 0)
      (gfx/rect g
                (ui/bounds (bounds :x) (bounds :y) fill-width (bounds :height))
                (ui/color :accent)
                5))))
```

Read available dimensions from `limits` with
[`ui/limit-ref`](/reference/otium.ui/#limit-ref), passing a fallback for when
the parent does not constrain that axis. Inside a `ui/column`, `limits` supplies
the column's inner width, so `ProgressBar` stretches across it at a height of 10
pixels.

`bounds` is in window coordinates, so `ui/paint` draws at `(bounds :x)` and
`(bounds :y)`, not at `0`. Drawing at `0` would place the bar in the top-left
corner of the window instead of where layout put the widget. Construct sub-areas
relative to `bounds` with [`ui/bounds`](/reference/otium.ui/#bounds).

Later drawing covers earlier drawing. Here `ProgressBar` paints the full
background track first, then paints the filled portion over it.

`ext.gfx` expects colors as packed RGBA integers such as `0x67d9c0ff`. Call
[`ui/color`](/reference/otium.ui/#color) to look up a palette keyword like
`:surface` or `:accent` and get its integer value.

Add `(ui/new ProgressBar {:key :progress :fraction (packed-fraction)})` to
`view` in `packing.ot` below the header row, then load the file. Marking items
packed moves the bar forward.

## What `ext.gfx` draws

`ext.gfx` has three drawing primitives: rectangles with optional rounded
corners, text, and single-color SVG images. There are no primitives for lines or
curves.

```otium
;; Rounded rectangle: context, bounds, color, optional corner radius
(gfx/rect g bounds (ui/color :surface) 6)

;; Text: context, bounds, string, font (:ui or :mono), size, color, wrap?
(gfx/text g bounds "5 days" :ui 14 (ui/color :text) #f)

;; SVG file tinted with one color: context, bounds, path, color
(gfx/image g bounds "icons/suitcase.svg" (ui/color :accent))
```

All three clip to the widget's bounds automatically.

## Handling pointer events: `DaySlider`

`DaySlider` sets how many days the trip lasts, from 1 to 30, stored as `:days`
in `state`. Add `:days 5` to the `defonce state` table in `packing.ot`:

```otium
(defonce state
  {:next-id 3
   :draft ""
   :days 5
   :items [{:id 1 :name "Passport" :packed? #f}
           {:id 2 :name "Rain jacket" :packed? #f}]})
```

Because `state` is defined with [`defonce`](/reference/otium.core/#defonce),
reloading `packing.ot` keeps the existing table in a window that is already
open. Add the missing key to the running process with `tools/otium-dev eval`:

```sh
tools/otium-dev eval --ns packing '(put! state :days 5)'
```

Like [`ui/text-field`](/reference/otium.ui/#text-field), `DaySlider` does not
own the trip length. It receives the current number through `:value` and calls
`:on-change` when the user moves the slider, keeping `:days` in `state`. It
keeps only one private `:state #t` slot, `track-width`, updated during
`ui/paint` so event handling can turn a horizontal pointer position into a day
between `min` and `max`.

```otium
(defclass DaySlider
  :is ui/Widget
  (value :init 1)
  (min :init 1)
  (max :init 30)
  (on-change :init nil)
  (track-width :init 200 :state #t))

(def (slider-value w local-x)
  (let ((span (max 1 (w :track-width)))
        (ratio (clamp (/ local-x span) 0 1)))
    (round (+ (w :min) (* ratio (- (w :max) (w :min)))))))

(def (set-slider! w next)
  (let ((clamped (clamp next (w :min) (w :max))))
    (when (and (w :on-change) (not (= clamped (w :value))))
      ((w :on-change) clamped))))

(defmethod (ui/measure (w DaySlider) limits)
  (ui/size (min 200 (ui/limit-ref limits :width 200)) 24))

(defmethod (ui/paint (w DaySlider) g bounds)
  (set! (w :track-width) (bounds :width))
  (let ((ratio (/ (- (w :value) (w :min)) (max 1 (- (w :max) (w :min)))))
        (track-y (+ (bounds :y) (/ (- (bounds :height) 6) 2)))
        (fill-width (* (bounds :width) ratio))
        (handle-x (+ (bounds :x) (* ratio (- (bounds :width) 16))))
        (handle-y (+ (bounds :y) (/ (- (bounds :height) 16) 2)))
        (handle-color (ui/color (if (g :pressed?) :accent-pressed :text))))
    (gfx/rect g (ui/bounds (bounds :x) track-y (bounds :width) 6) (ui/color :surface) 3)
    (when (> fill-width 0)
      (gfx/rect g (ui/bounds (bounds :x) track-y fill-width 6) (ui/color :accent) 3))
    (gfx/rect g (ui/bounds handle-x handle-y 16 16) handle-color 8)))
```

To respond to raw input, specialize
[`ui/handle-event`](/reference/otium.ui/#handle-event). Each event is a table
with a `:kind` keyword. Pointer events also include `:local-x` and `:local-y`,
the pointer's position relative to the widget's top-left corner:

```otium
(defmethod (ui/handle-event (w DaySlider) event)
  (case (get event :kind)
    ((:pointer-down :pointer-drag)
     (set-slider! w (slider-value w (get event :local-x 0)))
     :handled)
    ((:pointer-up) :handled)
    (else nil)))
```

Returning `:handled` tells [otium.ui](/reference/otium.ui/) that this widget
used the event. It stops the event from bubbling to parent containers and marks
the window dirty so the view redraws. For `:pointer-down`, returning `:handled`
also captures the pointer: the widget receives the `:pointer-drag` and
`:pointer-up` events that follow, even if the mouse moves outside the widget's
bounds while dragging. Returning `nil` lets the event continue to enclosing
widgets.

Add a row for the trip length and slider, and include `(trip-row)` in `view`:

```otium
(def (trip-row)
  (ui/row {:gap 12 :align-items :center}
          (ui/label {:color :muted :wrap #f :grow 1}
                    (str "Trip: " (state :days) (if (= (state :days) 1) " day" " days")))
          (ui/new DaySlider {:key :days
                             :value (state :days)
                             :on-change (fn (days) (put! state :days days))})))
```

Load `packing.ot`. Clicking or dragging anywhere along the track updates the day
count.

## Keyboard focus and arrow keys

By default, custom widgets cannot receive keyboard focus. To let `DaySlider`
take focus from `Tab` or a click, specialize
[`ui/default-focusable?`](/reference/otium.ui/#default-focusable?) to return
`#t`. Specializing [`ui/repeat-key?`](/reference/otium.ui/#repeat-key?) lets
holding down an arrow key keep stepping the value:

```otium
(defmethod (ui/default-focusable? (w DaySlider))
  #t)

(defmethod (ui/repeat-key? (w DaySlider) event)
  (if (member (get event :key) '("Left" "Right"))
      #t
      #f))
```

Show when the slider has focus by checking `(g :focused?)` in `ui/paint`. The
paint context `g` also carries `:pressed?`, `:hovered?`, and `:disabled?`. Draw
a `:focus` ring around the handle when focused:

```otium
(defmethod (ui/paint (w DaySlider) g bounds)
  (set! (w :track-width) (bounds :width))
  (let ((ratio (/ (- (w :value) (w :min)) (max 1 (- (w :max) (w :min)))))
        (track-y (+ (bounds :y) (/ (- (bounds :height) 6) 2)))
        (fill-width (* (bounds :width) ratio))
        (handle-x (+ (bounds :x) (* ratio (- (bounds :width) 16))))
        (handle-y (+ (bounds :y) (/ (- (bounds :height) 16) 2)))
        (handle-color (ui/color (if (g :pressed?) :accent-pressed :text))))
    (gfx/rect g (ui/bounds (bounds :x) track-y (bounds :width) 6) (ui/color :surface) 3)
    (when (> fill-width 0)
      (gfx/rect g (ui/bounds (bounds :x) track-y fill-width 6) (ui/color :accent) 3))
    (if (g :focused?)
        (begin
          (gfx/rect g (ui/bounds handle-x handle-y 16 16) (ui/color :focus) 8)
          (gfx/rect g (ui/bounds (+ handle-x 2) (+ handle-y 2) 12 12) handle-color 6))
        (gfx/rect g (ui/bounds handle-x handle-y 16 16) handle-color 8))))
```

Handle `"Left"` and `"Right"` on `:key-down` in `ui/handle-event`, returning
`nil` for other keys so shortcuts like `Ctrl+K` still bubble out to the outer
column:

```otium
(defmethod (ui/handle-event (w DaySlider) event)
  (case (get event :kind)
    ((:pointer-down :pointer-drag)
     (set-slider! w (slider-value w (get event :local-x 0)))
     :handled)
    ((:pointer-up) :handled)
    ((:key-down)
     (cond
       ((equal? (get event :key) "Left") (set-slider! w (- (w :value) 1)) :handled)
       ((equal? (get event :key) "Right") (set-slider! w (+ (w :value) 1)) :handled)
       (else nil)))
    (else nil)))
```

Load `packing.ot`, press `Tab` until the slider handle shows its focus ring, and
use the Left and Right arrow keys to change the trip length.

## Events a widget can receive

A widget's `ui/handle-event` method can receive these event kinds:

- `:pointer-down` when a mouse button is pressed over the widget. Returning
  `:handled` captures the pointer for the drag that follows.
- `:pointer-drag` while the pointer moves after this widget captured a press.
- `:pointer-up` when the mouse button is released after a capture.
- `:pointer-cancel` when a capture ends without a release, such as when the
  window loses focus.
- `:press` when a captured click is released inside the widget, or when a
  focused button is activated from the keyboard.
- `:wheel` when the scroll wheel moves over the widget, with `:dx` and `:dy`.
- `:key-down` when a key is pressed while the widget (or a descendant) has
  focus, with `:key` holding the key string such as `"Left"` or `"Ctrl+K"`.
- `:key-up` when a key is released.
- `:text-input` when typed characters arrive for a focused widget that accepts
  text, with `:text`.

If a widget only needs a click, you do not need `ui/handle-event` at all. Both
[`ui/row`](/reference/otium.ui/#row) and
[`ui/column`](/reference/otium.ui/#column) accept `:on-press` directly.

## Drawing less often with `ui/paint-key`

By default, a custom widget runs `ui/paint` on every frame. For a widget that
draws a lot, specialize [`ui/paint-key`](/reference/otium.ui/#paint-key) to
return a value that changes whenever `ui/paint` would draw something different.
While the key stays `equal?`, `otium.ui` reuses the previous drawing instead of
calling `ui/paint` again.

`otium.ui` already tracks the widget's bounds size and its `:focused?`,
`:pressed?`, `:hovered?`, and `:disabled?` flags, so you only need to include
the widget's own data:

```otium
(defmethod (ui/paint-key (w ProgressBar))
  (w :fraction))

(defmethod (ui/paint-key (w DaySlider))
  (list (w :value) (w :min) (w :max)))
```

Be careful not to leave anything out of `ui/paint-key`. If `DaySlider`'s key
returned `(list (w :min) (w :max))` and omitted `(w :value)`, dragging the
slider would update `state` while `otium.ui` kept replaying the old drawing,
leaving the handle frozen in place. If you are unsure, leave `ui/paint-key`
unspecialized; returning `nil` (the default) paints every frame.

## Complete `packing.ot`

Here is `packing.ot` from [Keyboard and focus](keyboard.md) with `ProgressBar`
and `DaySlider` added. It leaves out `ConfirmButton` and `Section` from the last
page to keep the program short:

```otium
(ns packing
  (:require (otium.ui :as ui)
            (ext.gfx :as gfx)))

(defonce state
  {:next-id 3
   :draft ""
   :days 5
   :items [{:id 1 :name "Passport" :packed? #f}
           {:id 2 :name "Rain jacket" :packed? #f}]})

(def (remaining-count)
  (for ((item :in (state :items))
        (n :sum 1 :when (not (item :packed?))))
    => n))

(def (packed-fraction)
  (let ((total (length (state :items))))
    (if (= total 0)
        0
        (/ (- total (remaining-count)) total))))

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

(defclass ProgressBar
  :is ui/Widget
  (fraction :init 0))

(defmethod (ui/measure (w ProgressBar) limits)
  (ui/size (ui/limit-ref limits :width 200) 10))

(defmethod (ui/paint-key (w ProgressBar))
  (w :fraction))

(defmethod (ui/paint (w ProgressBar) g bounds)
  (let ((fill-width (* (bounds :width) (clamp (w :fraction) 0 1))))
    (gfx/rect g bounds (ui/color :surface) 5)
    (when (> fill-width 0)
      (gfx/rect g
                (ui/bounds (bounds :x) (bounds :y) fill-width (bounds :height))
                (ui/color :accent)
                5))))

(defclass DaySlider
  :is ui/Widget
  (value :init 1)
  (min :init 1)
  (max :init 30)
  (on-change :init nil)
  (track-width :init 200 :state #t))

(def (slider-value w local-x)
  (let ((span (max 1 (w :track-width)))
        (ratio (clamp (/ local-x span) 0 1)))
    (round (+ (w :min) (* ratio (- (w :max) (w :min)))))))

(def (set-slider! w next)
  (let ((clamped (clamp next (w :min) (w :max))))
    (when (and (w :on-change) (not (= clamped (w :value))))
      ((w :on-change) clamped))))

(defmethod (ui/measure (w DaySlider) limits)
  (ui/size (min 200 (ui/limit-ref limits :width 200)) 24))

(defmethod (ui/default-focusable? (w DaySlider))
  #t)

(defmethod (ui/repeat-key? (w DaySlider) event)
  (if (member (get event :key) '("Left" "Right"))
      #t
      #f))

(defmethod (ui/paint-key (w DaySlider))
  (list (w :value) (w :min) (w :max)))

(defmethod (ui/paint (w DaySlider) g bounds)
  (set! (w :track-width) (bounds :width))
  (let ((ratio (/ (- (w :value) (w :min)) (max 1 (- (w :max) (w :min)))))
        (track-y (+ (bounds :y) (/ (- (bounds :height) 6) 2)))
        (fill-width (* (bounds :width) ratio))
        (handle-x (+ (bounds :x) (* ratio (- (bounds :width) 16))))
        (handle-y (+ (bounds :y) (/ (- (bounds :height) 16) 2)))
        (handle-color (ui/color (if (g :pressed?) :accent-pressed :text))))
    (gfx/rect g (ui/bounds (bounds :x) track-y (bounds :width) 6) (ui/color :surface) 3)
    (when (> fill-width 0)
      (gfx/rect g (ui/bounds (bounds :x) track-y fill-width 6) (ui/color :accent) 3))
    (if (g :focused?)
        (begin
          (gfx/rect g (ui/bounds handle-x handle-y 16 16) (ui/color :focus) 8)
          (gfx/rect g (ui/bounds (+ handle-x 2) (+ handle-y 2) 12 12) handle-color 6))
        (gfx/rect g (ui/bounds handle-x handle-y 16 16) handle-color 8))))

(defmethod (ui/handle-event (w DaySlider) event)
  (case (get event :kind)
    ((:pointer-down :pointer-drag)
     (set-slider! w (slider-value w (get event :local-x 0)))
     :handled)
    ((:pointer-up) :handled)
    ((:key-down)
     (cond
       ((equal? (get event :key) "Left") (set-slider! w (- (w :value) 1)) :handled)
       ((equal? (get event :key) "Right") (set-slider! w (+ (w :value) 1)) :handled)
       (else nil)))
    (else nil)))

(def (trip-row)
  (ui/row {:gap 12 :align-items :center}
          (ui/label {:color :muted :wrap #f :grow 1}
                    (str "Trip: " (state :days) (if (= (state :days) 1) " day" " days")))
          (ui/new DaySlider {:key :days
                             :value (state :days)
                             :on-change (fn (days) (put! state :days days))})))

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
             (ui/new ProgressBar {:key :progress :fraction (packed-fraction)})
             (trip-row)
             (entry-row)
             (ui/scroll {:key :items :grow 1 :gap 8}
                        (map item-row (state :items)))))
```

Next: [Testing an interface](testing.md).

<!-- generated from drawing.md.spec sha256:62ca5782762b2e21ef7435653291e14f1743bf6d3370e037467679b625f6e46b -->
