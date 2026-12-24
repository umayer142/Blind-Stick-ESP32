<?php
// The only file you need to edit on the server.

// Dashboard password for the family. Change it before uploading.
const DASH_PASSWORD = 'change-me';

// Secret shared with the stick. Must be the same as DEVICE_KEY in the firmware's secrets.h.
// Use a long random text (at least 16 characters).
const DEVICE_KEY = 'change-me-device-key';

const STICK_NAME = 'Blind Stick';
const TIMEZONE   = 'Asia/Dhaka';

// Family phone alerts through Telegram. Optional: leave the token empty to turn it off.
//  1. In Telegram, talk to @BotFather, send /newbot, copy the token here.
//  2. Every family member opens the bot and presses Start.
//  3. Open https://api.telegram.org/bot<TOKEN>/getUpdates and copy each "chat":{"id":...}
const TELEGRAM_TOKEN = '';
const TELEGRAM_CHATS = [];            // e.g. [123456789, 987654321]

// No data from the stick for this many seconds = offline
const OFFLINE_AFTER = 30;             // shown on the dashboard
const OFFLINE_ALERT_AFTER = 180;      // family is alerted

// Measurements older than this are deleted
const KEEP_DAYS = 90;
