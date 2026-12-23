# Donut

Spinning ASCII donut animation.

## Run

```bash
quad run donut.qd
```

Press Ctrl-C to stop.

## Features

- Terminal graphics
- `math::` trigonometry
- Animation loop, left on Ctrl-C through `signal::trap` and `signal::pending`, so that the
  cursor is shown again
- Words for the drawing (`clamp`, `glyph`, `frame`), with named values kept for the formula,
  where the names are the math
