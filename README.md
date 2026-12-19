# SquadLink PS3

PSL1GHT homebrew chat client for the Firebase Realtime Database used by the
attached SquadLink Pro page.

## Firebase schema

The client uses the database URL from the supplied page:

`https://football-game-2176c-default-rtdb.firebaseio.com`

Room messages are read from and posted to `rooms/<room>/messages.json`. Each
message uses the page's existing `sender` and `text` properties. Configure
Firebase Realtime Database rules to allow the intended access; this example
uses the page's unauthenticated REST arrangement and does not add Firebase
Authentication.

## Build

Install PSL1GHT and PS3 portlibs containing libcurl (built against mbedTLS),
Tiny3D, and libfont, then set `PSL1GHT` and `PS3DEV` as required by that
toolchain. Build and package with:

```sh
make
```

The GitHub Actions workflow builds on every push and uploads the package as an
artifact. It downloads the current CA bundle from `https://curl.se/ca/cacert.pem`
before building. Docker Hub currently publishes `ps3dev/ps3dev:submodules` but
no `:latest` tag, so the workflow uses the available tag rather than a reference
that fails to pull.

The output is `SquadLink_PS3.pkg` with APPID/TITLE_ID `SQLK00001`. `make pkg`
copies `release/USRDIR/*` into the package, including the curl CA root bundle
and bitmap font. At runtime these are read from
`/dev_hdd0/game/SQLK00001/USRDIR/cacert.pem` and
`/dev_hdd0/game/SQLK00001/USRDIR/font8x8_basic.bin`. TLS peer and hostname
verification remain enabled; do not remove verification or replace the CA
bundle with an untrusted file.

The 8x8 bitmap font is a small, locally defined ASCII font included in the
package.

Controls: X enters a room and username, Square writes a message, Triangle
refreshes, Up/Down scroll through loaded messages, and Circle returns to room
entry. The built-in display font covers basic Latin; the OSK and Firebase data
can accept UTF-8, but non-Latin text is shown as question marks.
