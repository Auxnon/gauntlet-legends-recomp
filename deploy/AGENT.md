# Deploying the browser version on a NixOS server: a runbook for an agent

The goal: https://gauntlet.makeavoy.com lets the owner and their friends play in a browser, and
together. It runs on the NixOS machine that serves makeavoy.com, behind site-delta, which routes
that name to `127.0.0.1:8064` (`DEPLOY.md` in github.com/Auxnon/site-delta).

```
Cloudflare (HTTPS) ─▶ site-delta :443 ─▶ 127.0.0.1:8064 server/serve.mjs ─▶ site/
```

## Rules

- `gauntlet-web.tar.gz` and what is in it hold the game's code. Never publish them, put them in a
  repository or an image registry, or serve them without the access code.
- Never print `/var/lib/gauntlet-web/env` to anyone but the owner.
- Don't open port 8064 in the firewall.
- `nixos-rebuild test` first, `switch` once it works.

## 1. Pack it (on the machine that builds the game)

```sh
tools/web.sh pack
scp target/web/gauntlet-web.tar.gz <server>:
```

It can't be built on the server from GitHub alone: the game's code comes from the owner's ROM.

## 2. Put it in place (on the server, as are the rest)

```sh
sudo mkdir -p /var/lib/gauntlet-web
sudo tar -C /var/lib/gauntlet-web --no-same-owner -xzf gauntlet-web.tar.gz && rm gauntlet-web.tar.gz
sudo test -e /var/lib/gauntlet-web/env || sudo sh -c 'umask 077;
  echo "ACCESS_CODE=$(openssl rand -hex 12)" > /var/lib/gauntlet-web/env'
```

Tell the owner the code. Players type it once; without one set, the server refuses everybody.

## 3. The NixOS configuration

```nix
{ pkgs, ... }: {
  systemd.services.gauntlet-web = {
    description = "Gauntlet Legends in a browser";
    wantedBy = [ "multi-user.target" ];
    after = [ "network.target" ];
    serviceConfig = {
      ExecStart = "${pkgs.nodejs}/bin/node /var/lib/gauntlet-web/server/serve.mjs /var/lib/gauntlet-web/site 8064";
      EnvironmentFile = "/var/lib/gauntlet-web/env";
      Restart = "on-failure";
      DynamicUser = true;
      ProtectSystem = "strict";
      ProtectHome = true;
      NoNewPrivileges = true;
    };
  };
}
```

Then `sudo nixos-rebuild test`. site-delta has to be a version that knows `gauntlet.makeavoy.com`:
update it by its own runbook if not.

## 4. Check it

```sh
systemctl is-active gauntlet-web
curl -s -o /dev/null -w '%{http_code}\n' https://gauntlet.makeavoy.com/             # 401: it wants the code
curl -s -o /dev/null -w '%{http_code}\n' https://gauntlet.makeavoy.com/game.wasm    # 401 too
```

Then `sudo nixos-rebuild switch`, and have the owner open it, give the code, and host a game.

| symptom | look at |
|---|---|
| the makeavoy.com site instead | site-delta is older than the route |
| 502 | `systemctl status gauntlet-web` |
| 403 "no access code set" | `ACCESS_CODE` in `/var/lib/gauntlet-web/env` |
| "The server for playing together can't be reached" | WebSockets in Cloudflare's dashboard, under Network |
| players are always "through the server" (browser console, `[direct]`) | their networks (no TURN server: the relay is the fallback); `ICE_SERVERS` in the env file (see `serve.mjs`) |

**Updating:** steps 1 and 2, then `sudo systemctl restart gauntlet-web`. It ends games being
played, and everyone has to have the new version to play together: reloading the page gets it.
