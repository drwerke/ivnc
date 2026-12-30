# Changelog

## 0.1.3 (2026-12-30)

- Settings page: Network, Automatic (default), Fast or Slow. On links with a long round trip more updates travel at the
  same time: with a simulated 150 ms round trip 15-20 updates per second instead of 5-10 (measured on a computer).
  Automatic follows the shortest recent round trip, so a link that is only short of bandwidth keeps the low delay of Fast.
- `ivncd --network auto|fast|slow`.
- Tried on an iPhone 3GS: the page, and changing Network while a viewer is connected. Speed on the device not measured yet.

## 0.1.2 (2026-12-29)

First release. Tried on an iPhone 3GS with iOS 6.1.6 and briefly on an iPad 4 with iOS 6.1.3.

- iPad with Retina display: upright picture, half size by default, H.264 level chosen by the size.
- The device does not go to sleep while a viewer is connected, and its sleep no longer stops the server.
- The camera preview no longer flickers.
- Settings page: image size Automatic, Full or Half.
- Hardware H.264 video, with a switch to go back to the software encoders.
- The screen is compared with NEON code; what went out as JPEG is sent again without losses once the screen is still.
- Fence and ContinuousUpdates: updates leave without waiting for a request, and nothing piles up on a slow network.
- Settings page: frames per second up to 30.

## 0.1.1 (not released)

- Page in Settings, in five languages: on and off, state, password, Wi-Fi access, quality, size, port.
- Tight with JPEG (libjpeg-turbo with NEON).
- Keyboard: text reaches the app in front, accents and the euro sign included.

## 0.1.0 (not released)

- First server: screen, touches, Home and lock, password, only through an SSH tunnel.
