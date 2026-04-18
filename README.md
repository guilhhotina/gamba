# gamba

small 2d engine in c with lua, glfw, glad and libspng

## build

```sh
cmake -Bbuild -H.
make -C build
```

## run

```sh
./build/bin/engine pong.lua
./build/bin/engine dvd.lua
./build/bin/engine rect.lua
./build/bin/engine brick_breaker.lua --fps --vsync
```

## notes

- fixed window size: 640x480
- lua api: `rect(x, y, w, h)` and `png(x, y, src)`
- callbacks: `tick()` and `key(name, pressed)`
- extra flags: `--fps`, `--scale=n`, `--vsync`
- gamepad mirrors arrow keys plus `space` and `enter`
