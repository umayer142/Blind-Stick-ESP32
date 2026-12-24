// Copy this file to secrets.h and fill in your own values. Never push secrets.h to GitHub.
#pragma once

// Address of push.php on your own server. Use https:// on the internet.
// For a test on your PC (XAMPP): "http://192.168.0.10/stick/push.php"
#define SERVER_URL "https://example.com/stick/push.php"

// Must be the same as DEVICE_KEY in the server's config.php
#define DEVICE_KEY "change-me-device-key"

// The stick joins whichever of these is in range. Put the home Wi-Fi and the
// hotspot of the phone the user carries, so that it also works outside.
#define WIFI_NETWORKS { {"home-wifi", "password"}, {"phone-hotspot", "password"} }
