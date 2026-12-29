#!/bin/sh
# A phone, a router and a server as network namespaces: real TLS connections
# through the rules of netguard and the appguard program.
# Usage: tests/appguard.sh <appguard> <rules for nft> <list of apps>
# The rules are those of the test "chat": person 1 may not use LINE, Telegram and x.example.
set -eu
prog=$1 nft=$2 apps=$3
dir=$(mktemp -d)
end() {
	kill $(cat "$dir"/*.pid 2>/dev/null) 2>/dev/null || true
	for n in phone router server; do ip netns del ag-$n 2>/dev/null || true; done
	rm -rf "$dir"
}
trap end EXIT
for m in nf_conntrack nft_queue nft_ct nft_reject_inet nft_nat nft_redir; do modprobe $m 2>/dev/null || true; done
for n in phone router server; do ip netns add ag-$n; ip -n ag-$n link set lo up; done
ip link add br-lan netns ag-router type veth peer name eth0 address aa:00:00:00:00:01 netns ag-phone
ip link add wan netns ag-router type veth peer name eth0 netns ag-server
ip -n ag-router addr add 10.9.1.1/24 dev br-lan
ip -n ag-phone addr add 10.9.1.2/24 dev eth0
ip -n ag-router addr add 10.9.2.1/24 dev wan
ip -n ag-server addr add 10.9.2.2/24 dev eth0
ip -n ag-router link set br-lan up; ip -n ag-router link set wan up
ip -n ag-phone link set eth0 up; ip -n ag-server link set eth0 up
ip -n ag-phone route add default via 10.9.1.1
ip -n ag-server route add default via 10.9.2.1
ip netns exec ag-router sysctl -qw net.ipv4.ip_forward=1 net.netfilter.nf_conntrack_acct=1
ip netns exec ag-router nft -f "$nft"

openssl req -x509 -newkey rsa:2048 -nodes -subj /CN=test -keyout "$dir/key" -out "$dir/cert" -days 2 2>/dev/null
# A blocked, segmented ClientHello can leave a partial record on the server.
# Accept the next connection independently and bound each handshake.
ip netns exec ag-server python3 - "$dir/cert" "$dir/key" <<'PY' &
import http.server, ssl, sys

context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
context.load_cert_chain(*sys.argv[1:])

class Page(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(200)
        self.end_headers()
        self.wfile.write(b"ok")

class Server(http.server.ThreadingHTTPServer):
    def finish_request(self, request, addr):
        request.settimeout(5)
        try:
            with context.wrap_socket(request, server_side=True) as tls:
                super().finish_request(tls, addr)
        except (ssl.SSLError, TimeoutError, ConnectionError):
            pass

Server(("10.9.2.2", 443), Page).serve_forever()
PY
echo $! > "$dir/server.pid"
ip netns exec ag-server python3 -m http.server 80 --directory "$dir" > /dev/null 2>&1 &
echo $! > "$dir/http.pid"
sleep 1

# get <name> [curl options]: does a page come back?
get() {
	name=$1; shift
	ip netns exec ag-phone curl -skS -o /dev/null --http1.1 --max-time 4 --resolve "$name:443:10.9.2.2" --resolve "$name:80:10.9.2.2" "$@" "https://$name/"
}
yes() { get "$@" || { echo "::error::$1 should work"; exit 1; }; echo "ok: $1 works"; }
no() { ! get "$@" || { echo "::error::$1 should be refused"; exit 1; }; echo "ok: $1 is refused"; }

yes gw.line.me # nobody listens to the queue: names are still filtered by DNS, but nobody loses the internet
ip netns exec ag-router "$prog" "$apps" 5300 0x400 "$dir/usage.json" &
echo $! > "$dir/appguard.pid"
sleep 1
yes www.example.org
yes www.facebook.com
no gw.line.me
no a.x.example
# Small segments: the name arrives in pieces.
ip -n ag-phone link set eth0 mtu 300
no obs.line-apps.com
yes www.example.org
ip -n ag-phone link set eth0 mtu 1500
! ip netns exec ag-phone curl -s -o /dev/null --max-time 4 --resolve line.me:80:10.9.2.2 http://line.me/ || { echo "::error::http"; exit 1; }
# A download that is much longer than what is looked at.
head -c 30000000 /dev/zero > "$dir/big"
test "$(ip netns exec ag-phone curl -s --max-time 20 -H 'Host: www.example.org' http://10.9.2.2/big | wc -c)" = 30000000
sleep 6
cat "$dir/usage.json"
python3 - "$dir/usage.json" <<'P'
import json, sys
u = json.load(open(sys.argv[1]))["1"]
assert u["line"]["blocked"] >= 3 and u["line"]["count"] == 0 and u["facebook"]["count"] == 1, u
P
kill -0 "$(cat "$dir/appguard.pid")"
echo "appguard works"
