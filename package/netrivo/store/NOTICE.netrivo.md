# iStore in this firmware

`luci/` is https://github.com/linkease/istore (MIT, see LICENSE), imported at
commit 326d21c5a9246f7828db4314349fb2483faf10b0. To update, apply the difference
between that commit and the new one with `git apply --directory=package/netrivo/store`
and change the commit here.

Changes made by netrivo:

- `luci-app-store` lists the apps in `root/usr/share/istore/apps/` first. They
  replace iStore entries of the same name. The web UI asks the router
  (`remote_api` in `controller/store.lua`) instead of the iStore server.
- `is-opkg` adds the netrivo package repository, the GitHub release
  `apps-<arch>` written by `scripts/export-store-apps.py`.
- The device ID sent to iStore is random instead of a hash of the MAC address.
- The store does not update itself. It is updated together with the firmware.

To add an app: build its packages as `=m` in `configs/xg2010g.config`, add
`apps/<name>.json` (`core` is the package whose version is shown) and a 128x128
icon `root/www/luci-static/resources/app-icons/<name>.png`.
