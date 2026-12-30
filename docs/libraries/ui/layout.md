# ✨ Layout and text

The packing list from [User interface](../ui.md) works, but every row sits flush
against the next and a long list runs off the bottom of the window. Layout in
[otium.ui](/reference/otium.ui/) arranges widgets inside nested rows and columns
that measure their contents and divide the window's space.

Keep `packing-window.ot` running from the previous page and run
`tools/otium-dev load packing.ot` after each change to see the update in place.

## Rows, columns, and spacing

Every layout is built from two containers:
[`ui/column`](/reference/otium.ui/#column)
stacks its children from top to bottom, and [`ui/row`](/reference/otium.ui/#row)
places them from left to right. Both accept the same spacing and decoration
options:

- `:padding` adds space inside all four edges of a container. When you want
  different horizontal and vertical padding, `:padding-x` and `:padding-y` set
  each axis separately and override `:padding` on that axis.
- `:gap` adds space between adjacent children without adding space at the outer
  edges.
- `:background` fills the container behind its children, and `:radius` rounds
  its corners.

Across the other axis (horizontally in a column, vertically in a row),
`:align-items` controls how children line up. The default is `:stretch`, which
makes children fill the container's cross axis. That is why rows fill the full
width of the outer column in `view`. Inside a row, a label is shorter than a
button, so `:align-items :center` lines them up along the vertical middle of the
row. You can also align children to `:start` or `:end`.

Update `item-row` in `packing.ot` to give each item a rounded card with padding:

```otium
(def (item-row item)
  (ui/row {:key (item :id)
           :gap 8
           :padding-x 12
           :padding-y 8
           :radius 8
           :background :surface
           :align-items :center}
          (ui/label {:grow 1
                     :color (if (item :packed?) :muted :text)}
                    (item :name))
          (ui/button {:key :pack
                      :on-press (fn () (toggle-packed! item))}
                     (if (item :packed?) "Packed" "Pack"))))
```

Load `packing.ot` and each item sits inside its own card with the label centered
beside the button.

## Sharing leftover space with `:grow`

By default, a widget takes only the space its content needs, or whatever fixed
`:width` and `:height` you give it. Setting `:grow` to a positive number tells
the widget to claim a share of whatever space is left over along its parent's
main axis. One sibling with `:grow 1` takes all of the leftover space; two
siblings with `:grow 1` and `:grow 2` split it in a 1:2 ratio.

The packing list needs `:grow 1` in two places:

- On the label in `item-row`. Without `:grow 1`, the label shrinks to the width
  of the item name and the Pack button sits right next to the text. With
  `:grow 1`, the label takes the remaining width of the row, pushing every Pack
  button to the right edge and giving long item names room to wrap.
- On the outer `ui/column` in `view`. The window lays out your view inside a
  vertical container sized to the window. Without `:grow 1` on that outer
  column, it is only as tall as its children, so nothing inside it has leftover
  vertical space to expand into. Adding `:grow 1` stretches the outer column to
  the full height of the window, which lets a scrolling list fill the rest of
  the screen.

## Scrolling a long list

When you add more items than fit in the 420-pixel window, the extra rows extend
past the bottom edge. Wrap the item rows in
[`ui/scroll`](/reference/otium.ui/#scroll)
and give both the outer column and the scroll container `:grow 1`:

```otium
(def (view)
  (ui/column {:grow 1 :padding 20 :gap 12}
             (ui/label {:size 24} "Packing list")
             (ui/label {:color :muted} (str (remaining-count) " left to pack"))
             (entry-row)
             (ui/scroll {:key :items :grow 1 :gap 8}
                        (map item-row (state :items)))))
```

The title, subtitle, and `entry-row` keep their natural heights, and the scroll
container takes whatever vertical space remains. When the rows inside it exceed
that height, mouse wheel scrolling moves through the list.

`ui/scroll` stores its scroll offset on the mounted widget instance. As long as
the scroll container stays matched across updates, adding items, toggling them
packed, or reloading `packing.ot` keeps the current scroll position instead of
jumping back to the top.

For a log or chat view where new lines append at the bottom, pass
`:stick-to-bottom #t`:

```otium
(ui/scroll {:grow 1 :gap 4 :stick-to-bottom #t}
           (map (fn (line) (ui/label {:font :mono :size 14} line)) log-lines))
```

With `:stick-to-bottom #t`, the scroll area stays pinned to the end as new
children arrive. If the user scrolls up to read earlier lines, it stops
following until they scroll back to the bottom.

## Text

[`ui/label`](/reference/otium.ui/#label) controls how text looks and fits inside
a layout:

- `:size` sets the font size in logical pixels (the default is `16`).
- `:weight` sets the font weight from `1` to `1000`, such as `600` for semibold
  or `700` for bold. Leaving it out keeps the font's default weight.
- `:font` selects a typeface: `:ui` (the default proportional font) or `:mono`
  (a monospace font suited to counts, code, and tabular numbers).
- `:wrap` controls line wrapping. It defaults to `#t`, so a long item name
  inside a `:grow 1` label wraps onto a second line instead of running into the
  Pack button. Pass `:wrap #f` when a label should stay on one line, such as a
  compact counter in a header row.

You can put the title and remaining count on one header row using these options:

```otium
(ui/row {:gap 8 :align-items :center}
        (ui/label {:size 24 :weight 700 :grow 1} "Packing list")
        (ui/label {:font :mono :size 14 :color :muted :wrap #f}
                  (str (remaining-count) " left to pack")))
```

The title grows to fill the row, and `:wrap #f` keeps the monospace counter on
one line at the right edge.

## Colors

Options such as `:color`, `:background`, and `:border` accept either a keyword
from [`ui/palette`](/reference/otium.ui/#palette) or a packed 32-bit RGBA
integer written in hexadecimal as `0xRRGGBBAA` (for example `0x67d9c0ff` for
opaque teal, or `0x67d9c080` for half-transparent).
[`ui/color`](/reference/otium.ui/#color) resolves a palette keyword to its
integer value and passes integers through:

```otium
(= (ui/color :accent) 0x67d9c0ff) ;; => #t
```

The built-in palette names describe UI roles: `:text` and `:muted` for
foreground text, `:surface` and `:input` for backgrounds, `:accent` and
`:on-accent` for primary actions, plus `:focus`, `:selection`, and `:disabled`.

Prefer palette names over raw integers. Built-in widgets like `button` and
`text-field` draw from the same palette, so using names keeps your own rows and
labels visually consistent with them. Names also document what a color means in
context (`:muted` for a packed item, `:surface` for a card) instead of hiding
its purpose behind a hex literal. Reach for an RGBA integer only when you need a
specific shade that is not a UI role.

## Icons

[`ui/icon`](/reference/otium.ui/#icon) draws an SVG icon by keyword `:name`,
with `:size` in logical pixels (default `16`) and `:color` as a palette keyword
or RGBA integer (default `:text`).

The bundled icons come from Phosphor Icons and live in
`native/ui/icons/regular/`. Pass the filename without `.svg` as a keyword, such
as `:caret-right`, `:plus`, or `:house`.

Adding a `:caret-right` icon at the start of `item-row` marks unpacked items in
`:accent` and fades them to `:muted` once packed:

```otium
(ui/icon {:name :caret-right
          :size 14
          :color (if (item :packed?) :muted :accent)})
```

## Updated `item-row` and `view`

Replace `item-row` and `view` in `packing.ot` with these versions, keeping
`state`, `remaining-count`, `add-item!`, `toggle-packed!`, and `entry-row` from
the first page unchanged:

```otium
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
  (ui/column {:grow 1 :padding 20 :gap 12}
             (ui/row {:gap 8 :align-items :center}
                     (ui/label {:size 24 :weight 700 :grow 1} "Packing list")
                     (ui/label {:font :mono :size 14 :color :muted :wrap #f}
                               (str (remaining-count) " left to pack")))
             (entry-row)
             (ui/scroll {:key :items :grow 1 :gap 8}
                        (map item-row (state :items)))))
```

Load `packing.ot` with `tools/otium-dev load packing.ot`, add enough items to
fill the window, and scroll through the list. For the full list of options on
each widget, see the [otium.ui](/reference/otium.ui/) reference.

Next: [Keyboard and focus](keyboard.md).

<!-- generated from layout.md.spec sha256:6709af02a8cf02fa47d5d651f24cab5274d7d4f4b2bd8a8b848b6d7831710797 -->
