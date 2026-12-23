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
- The rotation angles kept on the stack, and a word for each step from a point on the torus to the
  screen (`circle`, `rotate`, `project`, `cell`, `shine`), with names kept where a value is used
  several times
