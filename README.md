# Viamiora

Viamiora is an independent macOS app for scheduling and joining Mividas meetings. See those meetings alongside supported calls from Apple Calendar. Join in the app when supported or open the call in your browser. You choose the Mividas portal and whether to connect Calendar and Contacts.

[Product page and documentation](https://yunabraska.github.io/Viamiora/)

[Download Viamiora for macOS](https://yunabraska.github.io/Viamiora/install.html)

## Build locally

Requires macOS, CMake 3.24+, Ninja, and Qt 6.11+ with Quick, Quick Controls, Network, Concurrent, WebView, Linguist Tools, and Test. CI uses the official Qt 6.12.1 macOS kit.

On macOS, use `make build`, `make test`, `make run`, `make check` (full local checks) or `make package` (local package only).
Set `VIAMIORA_QT` to the Qt kit prefix if `qtpaths` is not on your path.

Local builds derive the current UTC date version. CI passes the same date as `-SNAPSHOT` for merge builds and the stable date for a public release.

For a stable local signature, put `VIAMIORA_SIGN_IDENTITY=<installed identity>` in the ignored `.env.local`. Homebrew Qt builds can require the host's macOS version. The official Qt 6.12.1 build targets macOS 14.4 or later. Local builds are not distributable packages.

## Project status

macOS is the only supported platform. The public release is signed with Developer ID and notarized. The source and project artwork use [Apache-2.0](LICENSE). Qt remains separately licensed. Installed media tests and upgrades from a previous public release remain to be verified.

- [Meeting journey and portal behavior](docs/spec/meeting-journey.md)
- [Platform delivery and release gates](docs/spec/platform-delivery.md)
- [pull request qualification](.github/workflows/build-pr.yml)
- [main snapshot build](.github/workflows/build-merge.yml)
- [signed macOS release](.github/workflows/release.yml)
