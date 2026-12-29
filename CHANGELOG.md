# Changelog

## 0.1.2 (unreleased)

Tried on an iPhone 3GS with iOS 6.1.6.

- Hardware H.264 video, with a switch to go back to the software encoders.
- The screen is compared with NEON code; what went out as JPEG is sent again without losses once the screen is still.
- Fence and ContinuousUpdates: updates leave without waiting for a request, and nothing piles up on a slow network.
- Settings page: frames per second up to 30.

## 0.1.1 (unreleased)

- Page in Settings, in five languages: on and off, state, password, Wi-Fi access, quality, size, port.
- Tight with JPEG (libjpeg-turbo with NEON).
- Keyboard: text reaches the app in front, accents and the euro sign included.

## 0.1.0 (unreleased)

- First server: screen, touches, Home and lock, password, only through an SSH tunnel.
