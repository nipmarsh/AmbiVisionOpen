#include "mire.h"

namespace mire {

// The page: full-screen colour, follows /mire/state every 500 ms; tap or arrows still change it by hand.
static const char PAGE[] = R"HTML(<!doctype html>
<html>
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1, maximum-scale=1, user-scalable=no">
<title>AmbiVision test pattern</title>
<style>
  html, body { margin: 0; height: 100%; background: #fff; cursor: pointer; transition: background .2s; font-family: sans-serif; }
  #hint { position: fixed; left: 50%; bottom: 24px; transform: translateX(-50%); padding: 10px 16px; border-radius: 10px; background: rgba(0,0,0,.6); color: #fff; font-size: 15px; transition: opacity .6s; text-align: center; }
  body.quiet #hint { opacity: 0; }
</style>
</head>
<body>
<div id="hint"></div>
<script>
{
  const fr = /^fr/i.test(navigator.language || '');
  const colors = [['#ffffff', 'White', 'Blanc'], ['#000000', 'Black', 'Noir'], ['#ff0000', 'Red', 'Rouge'],
    ['#00ff00', 'Green', 'Vert'], ['#0000ff', 'Blue', 'Bleu'], ['#808080', 'Grey 50 %', 'Gris 50 %'],
    ['#4d4d4d', 'Dark grey 30 %', 'Gris foncé 30 %'], ['#e6e6e6', 'White 90 %', 'Blanc 90 %'],
    ['#cccccc', 'White 80 %', 'Blanc 80 %'], ['#b3b3b3', 'White 70 %', 'Blanc 70 %'],
    ['#ff8000', 'Orange', 'Orange'], ['#e0a080', 'Skin tone', 'Peau']];
  const hint = document.getElementById('hint');
  let i = 0, t;
  const show = () => {
    document.body.style.background = colors[i][0];
    hint.textContent = colors[i][fr ? 2 : 1] + (fr ? ' : la télécommande choisit la couleur. F : plein écran.'
      : ': the remote chooses the colour. F: full screen.');
    document.body.classList.remove('quiet');
    clearTimeout(t); t = setTimeout(() => document.body.classList.add('quiet'), 2500);
  };
  const go = (d) => { i = (i + d + colors.length) % colors.length; show(); };
  document.addEventListener('click', () => go(1));
  document.addEventListener('dblclick', () => document.documentElement.requestFullscreen?.().catch(() => {}));
  document.addEventListener('keydown', (e) => {
    if (e.key === 'ArrowRight' || e.key === ' ' || e.key === 'Enter') go(1);
    if (e.key === 'ArrowLeft') go(-1);
    if (e.key.toLowerCase() === 'f') document.documentElement.requestFullscreen?.().catch(() => {});
  });
  show();
  let seen = null;
  const poll = async () => {
    try {
      const m = await (await fetch('/mire/state', { cache: 'no-store' })).json();
      if (m.at !== seen && colors[m.c]) { i = m.c; show(); }
      seen = m.at;
    } catch (e) { /* device unreachable: the pattern stays as it is */ }
    setTimeout(poll, 500);
  };
  poll();
}
</script>
</body>
</html>
)HTML";

static std::string reply(const char *status, const char *type, const std::string &body, bool head)
{
    std::string r = std::string("HTTP/1.0 ") + status + "\r\nContent-Type: " + type +
                    "\r\nContent-Length: " + std::to_string(body.size()) +
                    "\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n";
    if (!head) r += body;
    return r;
}

std::string respond(const std::string &request, const State &state)
{
    if (request.find("\r\n\r\n") == std::string::npos && request.find("\n\n") == std::string::npos) {
        if (request.size() < MAX_REQUEST) return {};
        return reply("400 Bad Request", "text/plain", "Bad request\n", false);
    }
    const size_t sp1 = request.find(' ');
    const size_t sp2 = sp1 == std::string::npos ? sp1 : request.find_first_of(" \r\n", sp1 + 1);
    if (sp2 == std::string::npos) return reply("400 Bad Request", "text/plain", "Bad request\n", false);
    const std::string method = request.substr(0, sp1);
    std::string path = request.substr(sp1 + 1, sp2 - sp1 - 1);
    if (const size_t q = path.find('?'); q != std::string::npos) path.resize(q);
    const bool head = method == "HEAD";
    if (method != "GET" && !head) return reply("405 Method Not Allowed", "text/plain", "Method not allowed\n", false);
    if (path == "/" || path == "/mire" || path == "/mire/") return reply("200 OK", "text/html; charset=utf-8", PAGE, head);
    if (path == "/mire/state") {
        const int c = state.colour < 0 || state.colour >= COUNT ? 0 : state.colour;
        std::string device; // identifier checked by remote_proto (letters, digits, '-'): nothing to escape
        if (state.deviceSet) device = ",\"device\":\"" + state.device + "\"";
        return reply("200 OK", "application/json",
                     "{\"c\":" + std::to_string(c) + ",\"at\":" + std::to_string(state.seq) + ",\"want\":" + std::to_string(state.want) +
                         ",\"scan\":" + (state.scan ? "true" : "false") + device + "}", head);
    }
    return reply("404 Not Found", "text/plain", "Not found\n", head);
}

} // namespace mire
