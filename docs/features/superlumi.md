# SuperLumi

`pqmk superlumi-upload` defaults to [PQP](../pqp.md). On older firmware and legacy `superlumi` keymaps, add `--legacy` to every upload, information and erase command below. PQP requires a separate physical confirmation for each run, save and erase. The raw HID commands and insecure development option below apply only to legacy builds. PQP scripts can read four byte inputs, `host0` through `host3`, set by `pqmk pqp host_values --value '[1,2,3,4]'`.

SuperLumi changes a keyboard's RGB matrix lighting without reflashing: you write a small script, compile it on your computer and upload it to the running keyboard over raw HID, through USB or a 2.4 GHz dongle. The keyboard runs it as the `SCRIPT` RGB matrix effect.

The language is [LumiScript](https://github.com/YarmanKB/lumiscript) with additions: LumiScript scripts (`.lumi`) run as SuperLumi scripts, unless they use one of SuperLumi's new keywords as a name (see [Differences from LumiScript](#differences-from-lumiscript)), and SuperLumi scripts (`.slumi`) can also use the loops, statements and keyboard inputs below. Scripts compile to SuperLumi's own bytecode, which a small VM on the keyboard runs.

```make
SUPERLUMI_ENABLE = yes
SUPERLUMI_STORAGE = spi_flash  # optional: keep the uploaded script across restarts
```

SuperLumi needs `RGB_MATRIX_ENABLE` and an ARM keyboard with RAM to spare: AVR, STM32F0 and STM32L0 keyboards don't have the room. It turns on `RAW_ENABLE` and RGB matrix key press tracking, and works with and without VIA. `SUPERLUMI_STORAGE = spi_flash` needs an SPI NOR flash chip on an SPI bus QMK drives: `HAL_USE_SPI` in `halconf.h`, the SPI driver and pins (`SPI_DRIVER`, `SPI_SCK_PIN`, `SPI_MOSI_PIN`, `SPI_MISO_PIN`) and the chip's `EXTERNAL_FLASH_SPI_SLAVE_SELECT_PIN` in `config.h`; it sets `FLASH_DRIVER = spi` itself. Without storage, `--save` isn't available. To keep the script somewhere else, a keyboard can implement the `superlumi_storage_*()` functions in `superlumi.h` itself.

A keyboard also needs a key to confirm uploads with, with an LED, and preferably a second one to press with it, also with an LED (see [Confirming uploads](#confirming-uploads)):

```c
#define SUPERLUMI_CONFIRM_KEY 0, 13  // matrix row and column; the R87 Pro uses CAL
#define SUPERLUMI_CONFIRM_WITH 5, 9  // optional: pressed together with it, and blinks too; the R87 Pro uses Fn
```

```
pqmk superlumi-upload quantum/superlumi/examples/chomper.slumi          # run it now
pqmk superlumi-upload --save quantum/superlumi/examples/chomper.slumi   # and after restarts
pqmk superlumi-upload --erase                                             # stop the script and delete the saved one
pqmk superlumi-upload --info                                              # what the keyboard supports
pqmk superlumi-compile my_effect.slumi                                    # check and compile only
```

Uploading selects the `SCRIPT` effect without saving the mode; `--save` stores the script and saves the mode too. QMK saves the whole lighting setup whenever a setting is saved, though, so after a brightness key or VIA's save, the `SCRIPT` effect comes back after a restart too; without a saved script, it then shows the colour setting. `--erase` stops the running script, deletes the saved one, and goes back to the saved effect, or to the default one if the `SCRIPT` effect was saved. Saving and erasing write to the flash, which holds up the keyboard for a moment; running scripts don't (see [Limits and Safety](#limits-and-safety)). Saving a script that's already saved, or erasing when nothing is saved, leaves the flash alone.

QMK can't change the effect while the lighting is off, so turn it on before uploading, saving or erasing. Over Bluetooth there is no raw HID, so uploading only works over USB or a dongle.

PQP requires exactly one matching raw HID interface. If several match, the tool lists their paths and stops. Select a keyboard with `--device VID:PID` or use `--path` to distinguish identical keyboards. With `--legacy`, uploads and `--info` use the first matching SuperLumi keyboard and warn about the others. Legacy `--erase` still requires a single match.

The keyboard limits uploads to `SUPERLUMI_MAX_IMAGE`. Use `superlumi-compile --max-size` when compiling for a keyboard with a larger limit.

The `SCRIPT` effect comes after the core effects and the keyboard's own in the effect cycle, so the mode keys reach it, and adding SuperLumi doesn't change the other effects' numbers.

Without a script, for instance when the saved one was made for an older firmware, the `SCRIPT` effect shows the colour setting instead. Clearing the EEPROM (`QK_CLEAR_EEPROM`, or flashing firmware that resets it) doesn't delete a saved script: it still loads at startup, and runs when the `SCRIPT` effect is selected. Only `--erase` deletes it.

### Confirming uploads

A script sees which keys are pressed, so a program on the computer could find out what you type by uploading scripts and reading how they end. That's why the keyboard only runs an upload once you've agreed: after the upload, the confirm key (`SUPERLUMI_CONFIRM_KEY`) and the key to press with it (`SUPERLUMI_CONFIRM_WITH`, Fn on the R87 Pro) blink white, over whatever the lighting shows. Press the two blinking keys together (just the one on keyboards without `SUPERLUMI_CONFIRM_WITH`) and the script runs. Both are fixed keys on the keyboard, not keycodes, so remapping keys (with VIA, say) can't move them. The confirm key only counts once it has blinked for half a second, and only as a fresh press with no other key held: one already held down when it started blinking, or pressed while another key was held, has to be let go first.

The upload is cancelled, and the running script stays, by any of these:
- pressing any other key;
- 30 seconds passing (`SUPERLUMI_CONFIRM_TIMEOUT`, in milliseconds, at least 5000);
- the lighting not showing the blink: turned off, timed out, or asleep;
- a change of power or connection: the keyboard or the computer going to sleep or waking, USB being reset, the dongle or Bluetooth connection dropping, choosing another connection (USB, Bluetooth or the dongle) or another Bluetooth device, or unpairing one.

When the keyboard picks its connection by itself, moving to another computer doesn't cancel the upload, but the program that uploaded it loses contact with it: the keyboard only takes SuperLumi commands from its active connection. The upload still waits for your keys or the time, and the computer it moved to can read what's waiting, but can't upload anything else meanwhile.

From the moment the keys first blink, neither the confirming nor the cancelling press reaches the computer or counts as a key press for the lighting, and scripts don't see those keys held down either, nor the second blinking key when it was held down from before; keys held down from before still let go normally. Encoders aren't keys: turning one neither confirms nor cancels. A newly started script also doesn't see the keys typed before you agreed. A key pressed before the keys first blink goes to the computer as usual and doesn't cancel. `pqmk superlumi-upload` says when to press the keys, and waits for it. Only press them once it says so: keys that blink before then, or after it reports a problem, may be blinking for another program's upload.

Every program that has the keyboard open sees its answers, so another program could try to slip its own script in. While an upload waits, the keyboard refuses other uploads, and `pqmk superlumi-upload` reads the waiting script back before it asks you to press the keys: if another program changed it on the way, or got its own upload waiting first, it tells you not to. Each upload also carries a random token that only `pqmk superlumi-upload` and the keyboard know (the keyboard leaves it out of its answers), so if the keyboard restarts while an upload waits, another program's upload can't pass for yours. Compiled scripts (`.slb`) are checked for their length and checksum before they're sent, so a file cut short can't be completed by someone else on the way. While an upload waits, the keyboard also refuses saving and erasing, so only you or the time can end it. After an upload ends, the keyboard takes no new one for two seconds (`SUPERLUMI_CONFIRM_COOLDOWN`, in milliseconds). After a cancel that wasn't your key press (the lighting going off, sleep, a connection change), it takes none until the cancelled upload's 30 seconds would have run out: a program that turned the lighting off and on just as `pqmk` asked you to press can't have its own upload blinking in place of yours moments later. A key you still hold can't confirm the next upload, because only a fresh press counts. The keyboard only ever answers that the upload is waiting, confirmed or cancelled, never which key you pressed. A program can still tell from the moment the answer turns to cancelled when you pressed a key while an upload waited; the blinking keys show when that's possible.

The keyboard checks the script before the keys blink, so a broken script is rejected straight away. With PQP, confirm once to run the script and again to save it with `--save`. Wait for the second prompt before pressing the keys again. An `--erase` request has its own confirmation. Only `--legacy` skips confirmation for saving and erasing. A saved script loads at startup.

A keyboard without `SUPERLUMI_CONFIRM_KEY`, or with a confirm key (or `SUPERLUMI_CONFIRM_WITH` key) that has no LED, refuses uploads. On legacy builds, `#define SUPERLUMI_INSECURE` makes it run them straight away instead, like `VIA_INSECURE`, for development. `pqmk superlumi-upload --info` shows which way the keyboard works.

## Examples

`quantum/superlumi/examples/chomper.slumi` turns every key you press into a glowing white pill, and sends a yellow chomper across the keyboard to eat them. `chomper.lumi` is the same in plain LumiScript.

`quantum/superlumi/effects/` has every core RGB matrix effect as a script, named after the effect (`cycle_left_right.slumi`, `typing_heatmap.slumi`, ...): a good starting point for your own variations. A test runs each next to the built-in effect: the ones that don't depend on random numbers look the same, to within a few steps of colour. Effects that use random numbers (starlight, raindrops, the pixel effects, digital rain) behave the same way but light different keys. At the lowest speed setting, the reactive effects stop fading a key pressed more than about 33 seconds ago, where the built-in ones keep fading until QMK forgets the press after about 65 seconds: `hit_age()` doesn't count past 32767 milliseconds.

## The Language

A script has up to three sections. `render` is required and runs for every LED of every frame; its `color` statement sets the LED's colour. `update` runs once per frame before it, and `init` whenever the effect starts over: when the script is uploaded, the effect is selected again, the lighting is turned back on, or the keyboard wakes from sleep or the lighting timeout. Every variable is reset to its starting value before `init` runs.

```
type animation

const SPEED = 0.2
global var time = 0
key var heat = 0

update {
    time = (time + dt * speed * SPEED) % 360
    for j in hits - new_hits..hits {
        heat[hit_key(j)] = 100
    }
}

render {
    heat = max(heat - dt * 0.1, 0)
    color if heat > 0 { hsv(hue, sat, heat) } else { hsv(time + x, 100, 30) }
}
```

Every value is a number, computed in 16.16 fixed point: fractions work, but values only go up to about ±32767, so a value that keeps growing has to wrap, as `time` does above with `%`. Past that range, `+`, `-`, `*` and `/` wrap around rather than stop at the largest number. The compiler works out constant calculations with the keyboard's own arithmetic, so `0.1 + 0.2 == 0.3` is true both in a `const` and at run time. Where that arithmetic wouldn't give the right answer, because a constant calculation leaves the range on the way or a built-in such as `pow()` would stop at the largest number, the compiler reports an error instead, wherever the calculation is used, even as a channel of `rgb()`. Values in code that never runs aren't checked: an `if` or loop whose constants rule it out, or code after a `break`, `continue` or `return` that is always taken (its names, calls and `break`s still are). The compiler goes by constants alone, worked out from the left, so `if 0 && pressed` rules out its code, but `if pressed && 0` doesn't, since `pressed` is worked out first. Colours from `rgb()`, `rgb_raw()` and `hsv()` can be stored and passed on, but not used in arithmetic. The keyboard's brightness setting scales every colour, so scripts draw at full brightness. Like most built-in effects, colours then go through QMK's brightness curve, which makes dim values darker than their number suggests: `hsv(0, 0, 50)` lights a key at about a fifth of full power, not half. Colours from `rgb_raw()` skip the curve, for channels meant as they are, the way QMK's Digital Rain effect sets them; the brightness setting still scales them.

### Declarations

|Declaration                  |Meaning                                                                       |
|-----------------------------|------------------------------------------------------------------------------|
|`const N = 5`                |A compile-time constant                                                       |
|`global var a = 0`           |A value kept across frames                                                    |
|`global var a[4] = 0`        |An array of values                                                            |
|`global var m[rows][cols] = 0`|One value per matrix position; `[keys]`, `[rows]` and `[cols]` size an array to the keyboard|
|`key var glow = 0`           |One value per key (LED). In `render`, `glow` is the current LED's; anywhere, `glow[k]` is LED `k`'s|
|`key var trail[3] = 0`       |Three values per key: `trail[i]` is the current LED's, `trail[i][k]` LED `k`'s; `i` must be a compile-time number|
|`let a = x * 2`              |A local that can't change                                                     |
|`var a = 0`                  |A local that can                                                              |

Starting values are compile-time constants.

### Statements

|Statement                       |                                                                           |
|--------------------------------|---------------------------------------------------------------------------|
|`a = b`, `a += b` (`-=` `*=` `/=` `%=`)|Assignment                                                          |
|`if a { } else if b { } else { }`|Also as a value: `color if a { red } else { blue }`                       |
|`for i in 0..n { }`             |`i` runs from 0 to `n - 1`; `n` can be computed while running              |
|`while a { }`                   |                                                                           |
|`break`, `continue`             |In loops                                                                   |
|`return`                        |Leaves the section; in `render`, the LED keeps the colour set so far (black if none)|
|`color c`                       |In `render`: the LED's colour                                              |

Operators are `+ - * / %`, comparisons, `&& || !` and parentheses; a comparison is 1 or 0. A statement ends at the end of its line, or where the next one starts on the same line (`a = 1 b = 2`); `//` starts a comment.

### Inputs

|Input              |Where       |Value                                                                         |
|-------------------|------------|------------------------------------------------------------------------------|
|`x`, `y`           |`render`    |The LED's position: x from 0 to 100 across the keyboard, y on the same scale (`--range` changes 100)|
|`dt`, `delta_ms`   |`update`, `render`|Milliseconds since the last frame, at most 1000; 0 after the effect starts over|
|`speed`            |`update`, `render`|The speed setting, 1.0 in the middle (0..2)                             |
|`pressed`          |`render`    |Whether the LED's key is held down                                            |
|`press`, `pressed_percentage`|`render`|100 while the key is held, else 0                                       |
|`hue`              |anywhere    |The colour setting's hue, 0..360                                              |
|`sat`              |anywhere    |The colour setting's saturation, 0..100                                       |
|`keys`, `rows`, `cols`|anywhere |The number of LEDs, matrix rows and matrix columns                            |
|`hits`             |anywhere    |How many recent key presses `hit_*` can see (with `RGB_MATRIX_KEYRELEASES`, releases instead)|
|`new_hits`         |anywhere    |How many of them are new since the last frame: the last ones, `hits - new_hits` up to `hits`. Only the last `LED_HITS_TO_REMEMBER` presses are kept (8 by default), so more presses between two frames leave out the earliest|
|`center_x`, `center_y`|anywhere |The middle of the keyboard, like `x` and `y`                                  |
|`index`            |`render`    |The LED's number                                                              |
|`modifier`         |`render`    |Whether the LED is a modifier key                                             |

`x`, `y`, `dt`, `speed` and the `press` inputs are LumiScript's and can't be redeclared, not even as locals or loop variables. A script may declare its own variables with the names of SuperLumi's inputs; its own then win, so LumiScript scripts that already use those names keep working.

### Functions

|Function                    |                                                                              |
|----------------------------|------------------------------------------------------------------------------|
|`rgb(r, g, b)`              |A colour from 0..255 channels                                                 |
|`rgb_raw(r, g, b)`          |The same, without the brightness curve                                        |
|`hsv(h, s, v)`              |A colour from hue 0..360, saturation and value 0..100                         |
|`abs`, `min`, `max`, `clamp(v, lo, hi)`|As in LumiScript, `clamp` gives `hi` if `lo > hi`                  |
|`floor`, `ceil`, `round`    |                                                                              |
|`sqrt`, `pow(a, b)`         |                                                                              |
|`sin`, `cos`, `atan2(y, x)` |In radians                                                                    |
|`dist(x1, y1, x2, y2)`      |The distance between two points                                               |
|`lerp(a, b, t)`             |`a + (b - a) * t`                                                             |
|`rand()`                    |A random number from 0 to 1                                                   |
|`key_x(k)`, `key_y(k)`      |LED `k`'s position, like `x` and `y`                                          |
|`key_pressed(k)`            |Whether LED `k`'s key is held down                                            |
|`key_at(row, col)`          |The LED at a matrix position, or -1                                           |
|`hit_x(j)`, `hit_y(j)`      |Where the `j`th recent key press was, like `x` and `y`                        |
|`hit_key(j)`                |Its LED                                                                       |
|`hit_age(j)`                |How long ago it was, in milliseconds, up to 32767                             |

The inputs from `hue` on, `rgb_raw()` and the functions from `atan2` on, and `const`, `var` locals, compound assignment, `while`, `break`, `continue`, `return`, `else if`, computed loop bounds and array indexes, and arrays sized to the keyboard are SuperLumi's additions to LumiScript.

### Differences from LumiScript

LumiScript computes in floats; SuperLumi uses 16.16 fixed point. Colours come out within a step or two of what floats give, which the tests check against a floating-point version of the LumiScript example, but values beyond about ±32767 overflow where floats would keep going: `counter = counter + dt` wraps after about 33 seconds. `rand()` uses QMK's `random16()`, so random effects differ in detail. Loops with constant bounds are unrolled, as LumiScript does: their bounds have to be whole numbers, a loop can cover at most 256 values, and nested ones can repeat their body at most 4096 times. Other loops run as loops, with their bounds rounded down to whole numbers; to keep a long loop from being unrolled, give it a bound held in a `global var`. `const`, `while`, `break`, `continue` and `return` are keywords in SuperLumi, so a LumiScript script can't use them as names. In LumiScript a colour is just a number; SuperLumi keeps the two apart, so where an `if` expression gives a colour on one side, the other side has to be a colour as well, or `0` written out for black. A variable that holds 0 isn't a colour: with `global var black = 0`, `if pressed { rgb(255, 0, 0) } else { black }` doesn't compile, where `global var black = rgb(0, 0, 0)` does.

## Limits and Safety

The keyboard checks every script before running it: a script that is corrupt, too large, or could use the stack wrongly is rejected, and the previous script keeps running. Division by zero gives 0.

A script never holds up the keyboard for long: it runs in slices of `SUPERLUMI_SLICE_OPS` instructions, between which the keyboard scans the keys and does everything else. Starting a handler call counts as 9 instructions, and costly built-ins as several (up to 30 for `pow()` with a fractional exponent), so a slice takes about the same time whatever the script does: about 1 ms on the R87 Pro. Most scripts finish a frame in one slice and are drawn at once. A heavier one carries on over several slices, and its LEDs are drawn as far as it got, as QMK's own effects draw their frames part by part; it animates at a lower frame rate, and `dt` keeps time. Each frame sees the keys, both those held down and recent hits, as they were when it started.

Split keyboards aren't supported yet: only the half connected over USB receives scripts, so the other half shows the colour setting.

A frame gets `SUPERLUMI_MAX_OPS` instructions, counted the same way, so an endless loop can't run forever: when they run out, the frame ends there, and the LEDs it hadn't drawn yet stay dark (`pqmk superlumi-upload --info` shows it happened).

|Define                       |Default|Description                                       |
|-----------------------------|-------|--------------------------------------------------|
|`SUPERLUMI_MAX_IMAGE`      |`2048` |Largest compiled script, in bytes                  |
|`SUPERLUMI_ARENA_SIZE`     |`1024` |Bytes for the script's arrays                      |
|`SUPERLUMI_MAX_OPS`        |`200000`|Instructions per frame                            |
|`SUPERLUMI_SLICE_OPS`      |`2000` |Instructions per slice                             |
|`SUPERLUMI_SPI_FLASH_ADDRESS`|After the wear-leveling blocks|Where `spi_flash` storage keeps the script: the start of a sector, before the chip's last one|

A script has up to 32 globals, 32 locals at a time and 6 arrays. Some locals are hidden: a loop with a computed bound uses two, `render` one for its colour, `a[i] += ...` one for each computed index, and in `init`, starting an array at a value other than 0 one per dimension. Code can nest 100 levels deep (brackets, calls, `if`s and loops), and one expression can have up to 1024 operators. While an expression is worked out, it can hold 16 values at a time, so `a - (b - (c - ...))` fits 15 levels; for `+`, `*`, `&`, comparisons, `min` and `max`, the compiler works out the deeper side first, so chains of those fit at any length. Each `key var`, and each element of a `key var` array, is an array; so is a global array sized to the keyboard or indexed with computed numbers. A global array only indexed with constants is a global per element instead. Arrays share `SUPERLUMI_ARENA_SIZE` bytes: 4 per element of numbers or colours, 1 per element of 0/1 flags. On the R87 Pro's 121 LEDs, a `key var` of numbers takes 484 bytes, so two fit in the default 1024 and a third doesn't; one of flags takes 121. The keyboard rejects a script whose arrays don't fit, and `pqmk superlumi-upload` says so. With the defaults, SuperLumi adds about 9.5 KB of flash and 8.6 KB of RAM (measured on the R87 Pro), and turns on raw HID if the keyboard doesn't have it already: `SUPERLUMI_MAX_IMAGE` bytes each for the running script, an upload in progress and the verifier's table, plus the arrays and 3 bytes per LED for the colours the script drew.

## Raw HID

With VIA, VIA passes SuperLumi's packets on, and a keymap can't have its own `raw_hid_receive()`. Keyboards without VIA get SuperLumi's raw HID handling from QMK's default `raw_hid_receive()`. A keymap with its own `raw_hid_receive()` can pass packets on:

```c
#include "raw_hid.h"
#include "superlumi.h"

void raw_hid_receive(uint8_t *data, uint8_t length) {
    if (superlumi_raw_hid_receive(data, length)) {
        raw_hid_send(data, length);
        return;
    }
    // ...
}
```

Packets start with `0xF5`, which VIA doesn't use. The commands, and how an upload waits for its confirmation, are in `quantum/superlumi/superlumi.c`.
