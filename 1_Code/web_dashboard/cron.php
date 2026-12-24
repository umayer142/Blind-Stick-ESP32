<?php
// Optional. Run every minute from cPanel > Cron Jobs so the family is told that the stick
// went silent even when nobody has the dashboard open:
//   * * * * * php /home/USER/public_html/stick/cron.php
if (PHP_SAPI !== 'cli') { http_response_code(404); exit; }
require __DIR__ . '/lib.php';
checkOffline();
sendAlerts();
