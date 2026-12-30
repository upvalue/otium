# ✨ Testing an interface

Clicking through a window by hand after every edit is slow and easy to skip. You
can test what an [otium.ui](/reference/otium.ui/) interface does in a plain
Otium script, without opening a window or loading a graphics library.

This works because of how the packing list from [User interface](../ui.md) and
[Keyboard and focus](keyboard.md) is split across two files. `packing.ot` holds
the data and a `view` function that returns plain widget descriptions.
`packing-window.ot` opens the window. A test file loads `packing.ot` alone,
mounts its view in memory, sends events to it, and checks what happened.
`otium.ui` depends on no graphics library, so these tests run anywhere Otium
runs.

The sections below build one test file, `packing-test.ot`, next to the finished
`packing.ot` from [Keyboard and focus](keyboard.md).

## Mounting a view and typing into it

A live interface lives in a retained tree created by
[`ui/root`](/reference/otium.ui/#root). Calling
[`ui/reconcile!`](/reference/otium.ui/#reconcile!) passes descriptions from
`(packing/view)` into that tree and mounts or updates the widget nodes inside
it.

A window calls `ui/reconcile!` for you after every event. In a test there is no
window loop, so you call it yourself after each step. Wrapping that call in a
small `refresh!` helper keeps the test readable.

Start `packing-test.ot` by mounting `packing/view`, typing `"Charger"` into the
`:draft` text field, and pressing the `:add` button:

```otium
(require (packing :as packing))
(require (otium.ui :as ui))
(require (otium.ui.input :as input))
(require otium.test :refer (check report))

(def tree (ui/root))

(def (refresh!)
  (ui/reconcile! tree (packing/view)))

(refresh!)

;; Type a new item and press Add.
(ui/send! (ui/find-key tree :draft) {:kind :text-input :text "Charger"})
(refresh!)
(check "add enabled once draft has text" #t (ui/enabled? (ui/find-key tree :add)))

(ui/send! (ui/find-key tree :add) {:kind :press})
(refresh!)

(check "item added to state"
       ["Passport" "Rain jacket" "Charger"]
       (map (fn (item) (item :name)) (packing/state :items)))
(check "draft cleared after add" "" (packing/state :draft))
(check "remaining count updated" 3 (packing/remaining-count))
```

[`ui/find-key`](/reference/otium.ui/#find-key) walks the mounted tree depth
first and returns the first node with the given `:key`.
[`ui/send!`](/reference/otium.ui/#send!) delivers a synthetic event directly to
that node's widget, and [`ui/enabled?`](/reference/otium.ui/#enabled?) reports
whether the node is currently enabled.

Notice the `(refresh!)` between typing and pressing Add. When the view first
mounts, `:draft` is blank, so the `:add` button is disabled. Typing into
`:draft` updates `(packing/state :draft)`, which is what enables `:add` on the
next pass. Without `(refresh!)`, `:add` would still be disabled in `tree`, and
`ui/send!` would ignore the press.

[`check`](/reference/otium.test/#check) and
[`report`](/reference/otium.test/#report) come from
[otium.test](/reference/otium.test/); see [Testing](../../guide/testing.md) for
how checks and test reports work.

## Pressing a button inside one row

Every item row in `packing.ot` gives its Pack button the same key, `:pack`.
Calling `(ui/find-key tree :pack)` always finds the first row's button.

To press the button in a particular row, find the row first by its own key, then
search inside that row. `ui/find-key` accepts any mounted node as its starting
point. Each `item-row` uses the item's `:id` as its `:key`, so row `2` is
`"Rain jacket"`. Add this to `packing-test.ot`:

```otium
;; Press Pack in one specific row (id 2, Rain jacket).
(let ((row (ui/find-key tree 2)))
  (ui/send! (ui/find-key row :pack) {:kind :press}))
(refresh!)

(check "rain jacket marked packed" #t ((get (packing/state :items) 1) :packed?))
(check "remaining count drops" 2 (packing/remaining-count))
```

## Testing a keyboard shortcut

`ui/send!` delivers an event to one widget's own event handler. It skips focus
management, `Tab` navigation, and `:keymap` lookups. To test a shortcut such as
`Ctrl+K`, route the key through the tree with `input/keyboard!` from
`otium.ui.input`, which is the same function a window uses.

Because `:draft` has `:autofocus #t`, it already holds focus in `tree`. Sending
`{:kind :key-down :key "Ctrl+K"}` through `input/keyboard!` walks outward from
`:draft` to the outer column, matches `"Ctrl+K"` in `:keymap`, and runs
`:clear-packed`. Append this to `packing-test.ot`:

```otium
;; Trigger the Ctrl+K shortcut through the tree.
(input/keyboard! tree {:kind :key-down :key "Ctrl+K"})
(refresh!)

(check "packed item cleared"
       ["Passport" "Charger"]
       (map (fn (item) (item :name)) (packing/state :items)))
(check "cleared row removed from tree" nil (ui/find-key tree 2))
```

After `(refresh!)`, the packed `"Rain jacket"` row is gone from `packing/state`,
and `(ui/find-key tree 2)` returns `nil`.

## Checking what shows, and when to check data instead

Sometimes you want to check what a widget itself displays or whether it is
enabled. [`ui/instance`](/reference/otium.ui/#instance) returns the live widget
object for a mounted node, and you read its slots like any other class instance.
A `ui/button` turns a string child into a `Label` node inside
[`ui/children`](/reference/otium.ui/#children). Finish `packing-test.ot` with
checks on the mounted widgets and a call to `report`:

```otium
;; Check widget slots and state on the remaining tree.
(check "draft field shows empty string" "" ((ui/instance (ui/find-key tree :draft)) :value))
(check "add disabled while draft is blank" #f (ui/enabled? (ui/find-key tree :add)))

(let ((pack-button (ui/find-key (ui/find-key tree 1) :pack))
      (pack-label (get (ui/children pack-button) 0)))
  (check "pack button shows Pack" "Pack" ((ui/instance pack-label) :text)))

(report "packing list")
```

Prefer checking your application's data (`packing/state` and
`packing/remaining-count`) over walking `ui/children` and reading widget slots.
Tests that index into `ui/children` break whenever you wrap a label in a row,
add an icon, or change wording, even when the program still works. Reach into
mounted widgets only for behaviour that lives in the view itself, such as
whether a button is disabled or what a text field holds.

Save the test beside `packing.ot` in the top directory of the Otium repository,
and run it from there:

```sh
./otium -L . packing-test.ot
```

```text
packing list: 11 checks passed
```

## Seeing what the window draws

Headless tests check state, events, and widget properties, and they cannot tell
whether padding, alignment, colors, or fonts look right on screen. For visual
checks, run the window with `--dev` and save a frame as PNG or BMP with
`tools/otium-dev capture`:

```sh
./otium --dev -L . packing-window.ot
```

In a second terminal:

```sh
tools/otium-dev capture packing.png
```

`capture` waits for the next rendered frame and writes it to `packing.png` so
you can open it or compare it against an earlier screenshot. If you are building
a terminal program instead of a windowed one, see [Terminal
interface](../tui.md), which can render a view straight to plain text in tests.

<!-- generated from testing.md.spec sha256:6fa953a8d855b92c34bbaa44a8bfabdbee80d8742bcdaee67ad1b8dd3e6bae29 -->
