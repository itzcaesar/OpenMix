# Development history

OpenMix 1.0.0 was built from [`c273f6f`](https://github.com/itzcaesar/OpenMix/commit/c273f6fb9799b7db6e05c320c7f781786b20c122). Earlier changes are listed below, newest first. Choose a commit ID to see its code and the files that changed.

## Windows audio and routing

| Commit | Change |
| --- | --- |
| [`797b775`](https://github.com/itzcaesar/OpenMix/commit/797b775695c71c7aac28133204b74b8d4087cd2a) | Adjust the updater's version comparison |
| [`37718a2`](https://github.com/itzcaesar/OpenMix/commit/37718a24484dae6abfde32e45ede1e419ef597cd) | Recover virtual microphone audio without raising the buffer target |
| [`ccfa8fb`](https://github.com/itzcaesar/OpenMix/commit/ccfa8fb7ab85d4fe7108f3e3d3222d18735cbe72) | Keep Windows app audio in order when playback resumes |
| [`55d9139`](https://github.com/itzcaesar/OpenMix/commit/55d91391cf4445777bf37e612524f33ad3440886) | Reduce clicks when browser audio packets arrive late |
| [`f68f7f7`](https://github.com/itzcaesar/OpenMix/commit/f68f7f7c9d3cbf75fcf5b3bfcadc3520820d4c94) | Check actual Windows playback before warning about duplicate audio |
| [`c4a5c85`](https://github.com/itzcaesar/OpenMix/commit/c4a5c8532b180c3be4941ec76ff9467d2cea37ad) | Mix multiple Windows apps on one strip with separate volume and mute |
| [`065daf5`](https://github.com/itzcaesar/OpenMix/commit/065daf591728f3e82bd79aee769c1e55d5621a20) | Hide individual processors from the context menu |
| [`148dc91`](https://github.com/itzcaesar/OpenMix/commit/148dc91c475347dd80d411f97f327627025a34c2) | Choose which built-in controls appear on strips and buses |
| [`f828193`](https://github.com/itzcaesar/OpenMix/commit/f8281933477f9c04a1791701a318ee773f28a5df) | Add markers, buffer recommendations, echo cancellation and saturation |
| [`b28a56e`](https://github.com/itzcaesar/OpenMix/commit/b28a56e185b57398c0558d37fc51fe2c5fb3e48d) | Add Audio Health and protect routes across scene changes |
| [`f0704af`](https://github.com/itzcaesar/OpenMix/commit/f0704afe01925d94a7463d628a0e7426009451d8) | Recover stalled Windows audio and steady small buffers |
| [`5e0a1ac`](https://github.com/itzcaesar/OpenMix/commit/5e0a1ac8f246afa42efd52d76b1fe93810c2dd22) | Improve ASIO timing, recording safety and mixer responsiveness |
| [`1bfe120`](https://github.com/itzcaesar/OpenMix/commit/1bfe120cd2ab5369d9bbd38ffed851373633676d) | Offer exclusive mode directly in OpenMix |
| [`4aac0f7`](https://github.com/itzcaesar/OpenMix/commit/4aac0f7f651febc9facddabd66ad2a8e254c754c) | Allow exclusive access on output buses |
| [`dff90f3`](https://github.com/itzcaesar/OpenMix/commit/dff90f37443a6453ed79600bbec4472c552c36a7) | Reduce the fixed delay of the low-latency noise model |
| [`5cb1c2b`](https://github.com/itzcaesar/OpenMix/commit/5cb1c2b37dfa6de838997721775c787f57370dcd) | Open ASIO inputs, add Stream Deck support and restore command search |

## Mixer controls and device setup

| Commit | Change |
| --- | --- |
| [`b5bf27c`](https://github.com/itzcaesar/OpenMix/commit/b5bf27c79cef9c50c4fd3d1fe9acb6135251adc4) | Run app tests offline and stop media lookups cleanly on exit |
| [`75fca77`](https://github.com/itzcaesar/OpenMix/commit/75fca775a557cfc93a58b358e37bc9295a559fa1) | Show bus IDs, media icons and toolbar hints |
| [`36e6231`](https://github.com/itzcaesar/OpenMix/commit/36e62310cdd52c9a642eef6be1ea9f48a9373b29) | Expose factory presets and clarify processor help |
| [`62b6502`](https://github.com/itzcaesar/OpenMix/commit/62b650288b833ba7d5e231ecf09c0eb21f7ab8cb) | Edit nameplate icons with a double click |
| [`3679dc7`](https://github.com/itzcaesar/OpenMix/commit/3679dc7d8321cf50058921845e3c551c502230d5) | Support keyboard navigation in the icon picker |
| [`b34cd7c`](https://github.com/itzcaesar/OpenMix/commit/b34cd7c1f09812d6d9a4a3a6d5fe779cb3090599) | Add searchable icons for strip and bus labels |
| [`e922b0c`](https://github.com/itzcaesar/OpenMix/commit/e922b0cb932e45535b8a42c95d7d99c8eeffcc29) | Clarify disconnection messages and buffer choices |
| [`36b9b3c`](https://github.com/itzcaesar/OpenMix/commit/36b9b3cc47f65e19d59ea1bb29a08010835057e0) | Fit longer source names and refine fader markings |
| [`6b7d083`](https://github.com/itzcaesar/OpenMix/commit/6b7d083334c9a030dadccc564f06298f86ab0fe2) | Simplify input indicators and remove the original command palette |
| [`163a96c`](https://github.com/itzcaesar/OpenMix/commit/163a96c8918a59b35291e7d6eb9eda7b3ef73a3b) | Remember strip views and mark disconnected devices |
| [`d6f9feb`](https://github.com/itzcaesar/OpenMix/commit/d6f9feb2e15ff10d891fba059023b285be5c9d50) | Fix graph rendering in the light theme |
| [`e96481d`](https://github.com/itzcaesar/OpenMix/commit/e96481d38d62f2791997c66c5a26e853819d5072) | Add voice presets, strip level history and update checksums |

## Recording, playback and sound design

| Commit | Change |
| --- | --- |
| [`70acb85`](https://github.com/itzcaesar/OpenMix/commit/70acb85fb2604a96e7e5c3528eddc6b084dee24d) | Stabilize crossfades, recording stems and replay capture |
| [`6800875`](https://github.com/itzcaesar/OpenMix/commit/6800875c1ff7dc704af99e8170aa07daaa06ea81) | Improve cue controls and resizable video previews |
| [`cc429b5`](https://github.com/itzcaesar/OpenMix/commit/cc429b568835973c50249551edb91d42d7e9c566) | Fix stalled audio after seeking in AAC files |
| [`8c22908`](https://github.com/itzcaesar/OpenMix/commit/8c229089e0800743c5fb7281e7eb0bc69cb9db45) | Reduce media startup time and correct the playhead display |
| [`38873f2`](https://github.com/itzcaesar/OpenMix/commit/38873f2d7094474b36cd2df0e2b342833c1907e1) | Improve video caching and playlist selection |
| [`7b910d3`](https://github.com/itzcaesar/OpenMix/commit/7b910d3143d91902195f7896d0163e828d02fa6a) | Add multitrack replay, OBS control and the command palette |
| [`742cde7`](https://github.com/itzcaesar/OpenMix/commit/742cde7978008f40e1c127159991c9e988cfb754) | Fit video previews to the editor window |
| [`87ed470`](https://github.com/itzcaesar/OpenMix/commit/87ed470816cc85fe0d256c7540d37bf2916e5cd7) | Add media playlists, video playback and non-destructive trimming |
| [`4d06e77`](https://github.com/itzcaesar/OpenMix/commit/4d06e77ea57af6d8d6eec3fb13a91f39b3e7b0d6) | Adapt the soundboard and browser footer to narrow windows |
| [`f378ae7`](https://github.com/itzcaesar/OpenMix/commit/f378ae7bf6a828cdcddd8b482559f050d6a4af9d) | Prevent doubled voices and gaps during neural denoising |
| [`e3f0300`](https://github.com/itzcaesar/OpenMix/commit/e3f0300c9f88e225833af40bc221cb9a8c4999ed) | Fix the update helper and clean up temporary downloads |
| [`a787938`](https://github.com/itzcaesar/OpenMix/commit/a7879381fec1af194a2003a8a8c2ecb22870532e) | Speed up soundboard triggers and fix online sound searches |
| [`5e4b3cc`](https://github.com/itzcaesar/OpenMix/commit/5e4b3cc835f09318f2783506e531e4ec4aec6db1) | Link bus levels and route soundboard sections independently |

## Desk layouts and monitoring

| Commit | Change |
| --- | --- |
| [`b688db7`](https://github.com/itzcaesar/OpenMix/commit/b688db747183c2c1b974116003976a9a4fa81479) | Add mix and MP3 recording and adapt the routing matrix to narrow windows |
| [`5d96d47`](https://github.com/itzcaesar/OpenMix/commit/5d96d47cf2b93bd34b966130166e66c9483d5045) | Show trim and sends on folded strips |
| [`f6e5d9d`](https://github.com/itzcaesar/OpenMix/commit/f6e5d9d29eb7ea502f69e1cfc64f86c4674eac47) | Improve nameplate contrast across themes |
| [`3221c3d`](https://github.com/itzcaesar/OpenMix/commit/3221c3d09e148ee690ac1199814a9b5f8980cffc) | Float the sidebar and map ten soundboard pads to number keys |
| [`55e9c45`](https://github.com/itzcaesar/OpenMix/commit/55e9c457774e9fd1a39b28b091c456bfa020b2d2) | Fix GPU pop-ups and center mono audio |
| [`2fc5773`](https://github.com/itzcaesar/OpenMix/commit/2fc577343d022d40dc35d530ad98c15784587c0c) | Group scenes, recording, loudness and mic checks in the sidebar |
| [`78c1849`](https://github.com/itzcaesar/OpenMix/commit/78c18496adbd465e42bb8e82795be3ccf091a679) | Move the soundboard to a sidebar and display active routes |
| [`c65b325`](https://github.com/itzcaesar/OpenMix/commit/c65b32570d1ca5a2cb7592543c0cef897d79ef02) | Show routing on hover and support dragging strips to buses |
| [`a68e276`](https://github.com/itzcaesar/OpenMix/commit/a68e2766fac99fda6cba0ea981ac718f1b1a9cf9) | Add session history, a mini mixer and a larger meter window |
| [`22a11f3`](https://github.com/itzcaesar/OpenMix/commit/22a11f3c937b1ad1bc7270b28723fd72cb9e56b2) | Add desk sections, locks and folding across an entire mixer |
| [`410081b`](https://github.com/itzcaesar/OpenMix/commit/410081b91ccb8075a651ab527ed1da5f47a81ebe) | Keep faders and meters visible on folded strips |
| [`bed41b9`](https://github.com/itzcaesar/OpenMix/commit/bed41b903831b4954d446e8891f0ef4cf82509f5) | Customize bus sections, clip indicators and strip width |
| [`d768011`](https://github.com/itzcaesar/OpenMix/commit/d768011d56c5099831711bb934d53e2da68da008) | Keep input numbers aligned with desk position and show controls per strip |
| [`9492e83`](https://github.com/itzcaesar/OpenMix/commit/9492e83926ae3cace5b2af3fcb9e297bbe8ef6ef) | Link faders and save compact desk layouts |
| [`713c94e`](https://github.com/itzcaesar/OpenMix/commit/713c94ef90a751353c631619f0b52e06fbb8637a) | Save the order of buses within each output group |
| [`24c906b`](https://github.com/itzcaesar/OpenMix/commit/24c906b5bf7a4c141673bc4f6a05123f2619b97d) | Reorder strips and customize bus colors and icons |

## Audio engine and remote control

| Commit | Change |
| --- | --- |
| [`82d4ffc`](https://github.com/itzcaesar/OpenMix/commit/82d4ffc530f3785eae34c6498c8a9335c5f4e89e) | Keep phone controls connected and derive release notes from the changelog |
| [`72f6687`](https://github.com/itzcaesar/OpenMix/commit/72f66877dfe4f913afef20f8ceb488958a3f5399) | Close the installer file before starting an update |
| [`90283a9`](https://github.com/itzcaesar/OpenMix/commit/90283a99ec3ff02a1a45bba6eb0561df2934e3ff) | Fix phone remote firewall setup and expand processor presets |
| [`491cf27`](https://github.com/itzcaesar/OpenMix/commit/491cf27566f7506035791dfdabecd4d5ad42261b) | Track virtual cable drift and log timing problems |
| [`7ffc720`](https://github.com/itzcaesar/OpenMix/commit/7ffc720874bc0ad55429f8f428d4b50f71348a7e) | Add low-latency denoising, direct monitoring and a latency breakdown |
| [`c1f022b`](https://github.com/itzcaesar/OpenMix/commit/c1f022b8bfb680d305a088af56b9498b27ab7cc1) | Parallelize audio processing and harden the worker pool |
| [`d0e182d`](https://github.com/itzcaesar/OpenMix/commit/d0e182de6b1b3f8ca1684fa1f28084d1b40cdad7) | Improve wireless and USB playback, desktop capture and app isolation |
| [`cbeb414`](https://github.com/itzcaesar/OpenMix/commit/cbeb4143e1499dd1ac2b95a2cc2c1b3368836d6b) | Introduce dynamic EQ, multiband compression and the Simple view |
| [`f07a1e2`](https://github.com/itzcaesar/OpenMix/commit/f07a1e2ee40b28d647a5bd236ce9acdffc76ffda) | Expand the phone remote and allow custom plugin folders |
| [`4de88ec`](https://github.com/itzcaesar/OpenMix/commit/4de88ecf83a14ea7880d3ef6056a7f66e9c339ec) | Add binaural panning, global scene shortcuts and ASIO registration |
| [`afbb8fc`](https://github.com/itzcaesar/OpenMix/commit/afbb8fc9a47b86c6cff1f5ac1acb8c08b0482eea) | Add voice effects, VoicePad snapshots and the ASIO bridge |
| [`3be71d8`](https://github.com/itzcaesar/OpenMix/commit/3be71d8dc4e53414cd0f3ec8ae201946501064ed) | Add pitch correction, strip reverb and limiting, and collapsible controls |
| [`3a8a6fc`](https://github.com/itzcaesar/OpenMix/commit/3a8a6fc1c972b29dceeaafa00416860cf879940a) | Pin the Virtual Cable strip and fix sound browser pagination |
| [`b011387`](https://github.com/itzcaesar/OpenMix/commit/b011387cebf8775c11fb0d4c55bfe3c7feb8c03f) | Add in-app updates, bus VoicePads and phone pairing by QR code |
| [`3c6ab8c`](https://github.com/itzcaesar/OpenMix/commit/3c6ab8c909d4894b97ef3892241dc626edb39c17) | Browse sounds, process plugins in the mixer and reduce UI overhead |
| [`409a8e7`](https://github.com/itzcaesar/OpenMix/commit/409a8e76eef19709498682ff6d0ee43836b3feb0) | Keep VoicePad modules persistent and align the voice controls |
| [`9bd29f1`](https://github.com/itzcaesar/OpenMix/commit/9bd29f1545551311390c97089b7f16c36e570598) | Add mix-minus, automix, talkback, monitor controls and linked faders |
| [`3d48e51`](https://github.com/itzcaesar/OpenMix/commit/3d48e510ee6cb8ad855d270b74836d2fa3d28a26) | Document the first Windows mixer and its release date |
