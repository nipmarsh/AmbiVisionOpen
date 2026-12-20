// Keeps other web sites away from the remote's API. A page open in the same browser could otherwise drive the box:
//   - by sending a POST to its address: the browser says where the page comes from (Origin), which must be us;
//   - by pointing its own name at our address (DNS rebinding): the request then carries that name (Host). Only
//     addresses and names that cannot be registered on the Internet are served.
// Requests without these headers (curl, the box downloading an update) pass: no browser sends them that way.
import net from 'node:net';

const LOCAL_NAME = /(^[^.]+|\.(local|lan|home|internal|home\.arpa))$/;

function hostname(host) {
  const h = host.startsWith('[') ? host.slice(1, host.indexOf(']')) : host.replace(/:\d*$/, '');
  return h.toLowerCase().replace(/\.$/, '');
}

/**
 * Reason to refuse a request, or null.
 * @param {{method: string, host?: string, origin?: string}} req
 * @param {string[]} extra  more host names to accept (AMBI_HOSTS: reverse proxy with a public name)
 */
export function refusal({ method, host, origin }, extra = []) {
  if (host) {
    const name = hostname(host);
    if (!net.isIP(name) && !LOCAL_NAME.test(name) && !extra.includes(name)) return 'Host name not allowed (AMBI_HOSTS)';
  }
  if (method !== 'GET' && method !== 'HEAD' && origin) {
    let from = null;
    try { from = new URL(origin).host; } catch { /* "null" or malformed */ }
    if (!from || from !== String(host).toLowerCase()) return 'Request from another origin refused';
  }
  return null;
}
