// The hardware test web page, served on the station IP. Private to the net component.
//
//   GET  /              the page (www/test.html)
//   GET  /api/status    hwtest::write_status as JSON
//   GET  /api/commands  [{"name","args","help","flags":["auto","interactive","destructive"]}, ...]
//   POST /api/exec      body: one command line. Reply: the command's text, streamed, ending in
//                       "@result <name> <PASS|FAIL|SKIP|INFO>". With ?format=json the reply is
//                       {"line","result","text","truncated"} once the command ends.
//                       Needs the header "X-Nerf: 1", so another web site cannot post to it.
#pragma once

#include "esp_err.h"

namespace net::web {

// Starts the server on port 80. Once started it stays up for the rest of the session: with the radio off it
// simply has no interface to listen on. Safe to call again.
esp_err_t start();

// True if start() has succeeded in this session.
bool started();

}  // namespace net::web
