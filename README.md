https://github.com/user-attachments/assets/b6112545-82e9-4ef6-ab9d-a4399eb8093d

# UE3 VR mods

VR mods for Unreal Engine 3 games, built on a shared core (`vrcore`): a DirectInput proxy DLL that hooks the game's view setup for stereo rendering and head tracking, and submits the frames to an OpenXR runtime (e.g. SteamVR) through DXVK.

| Game | Status |
|---|---|
| [Remember Me](src/games/rememberme/README.md) | Playable |
| [Enslaved: Odyssey to the West](src/games/enslaved/README.md) | Playable, early |

Each game's README covers its features, hotkeys and installation.

## Development

[Documentation index](meta/docs/README.md): [repository layout](meta/docs/layout.md), [building](meta/docs/building.md), [testing](meta/docs/testing.md), [deploying](meta/docs/deploying.md), [hot reload](meta/docs/hot-reload.md), [packaging](meta/docs/packaging.md), [adding another game](meta/docs/adding-a-game.md).

## License

zlib; see [LICENSE](LICENSE).
