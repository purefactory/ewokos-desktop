//! The EwokOS services an app calls through `host.call("ewok.<name>", data)`
//! (from `"nsh/host"`; the app's `nsh.json` grants them with
//! `"capabilities": { "host": ["ewok.*"] }`).
//!
//! All services are answered locally in-process by `/bin/nsh` (`runtime/src/services.rs`).
//!
//! | name                | data → result                                              |
//! |---------------------|------------------------------------------------------------|
//! | `fs.list`           | `{path}` → `{ok, path, entries:[{name,kind,size,mode}]}`   |
//! | `fs.read`           | `{path, max?}` → `{ok, path, size, mode, binary, truncated, text \| hex}` |
//! | `wm.subscribe`      | `{}` → `{windows:[{id,title,app,state,focused}]}`; then `ewok.wm.windows` |
//! | `wm.activate`       | `{id}` (deskd window id) → `null`                          |
//! | `wm.minimize`       | `{id}` → `null`                                            |
//! | `wm.maximize`       | `{id}` → `null`                                            |
//! | `wm.restore`        | `{id}` → `null`                                            |
//! | `wm.close`          | `{id}` → `null`                                            |
//! | `sys.launch`        | `{path, args?}` → `{pid}`                                  |
//! | `display.info`      | `{}` → `{width, height, shape, radius, safe}`              |
//! | `window.background` | `{window, image, fit?}` → `null` (a device image under it) |

use std::sync::Arc;

use crossbeam_channel::Sender;
use nsh_engine::{HostCall, HostChannel};

/// The prefix of every service's host-call name.
pub const PREFIX: &str = "ewok.";

/// Every `ewok.*` service exposed to NSH apps.
pub const SERVICES: &[&str] = &[
    "fs.list",
    "fs.read",
    "fs.write",
    "apps.list",
    "wm.subscribe",
    "wm.list",
    "wm.activate",
    "wm.minimize",
    "wm.maximize",
    "wm.restore",
    "wm.close",
    "wm.setPolicy",
    "wm.setMinTarget",
    "sys.launch",
    "display.info",
    "display.setMode",
    "display.setConfig",
    "display.setPower",
    "display.setInsets",
    "gesture.grab",
    "gesture.ungrab",
    "input.key",
    "input.text",
    "ime.catalog",
    "ime.state",
    "ime.selectSource",
    "ime.setSources",
    "ime.key",
    "ime.pick",
    "theme.get",
    "theme.set",
    "theme.list",
    "theme.resolve",
    "theme.validate",
    "theme.install",
    "theme.uninstall",
    "theme.export",
    "window.background",
    "window.selfId",
    "window.setBackdrop",
    "window.setTransform",
    "window.setRegions",
    "window.setSizeHints",
    "window.setCursor",
    "window.startMove",
    "window.startResize",
    "window.setCapturePreview",
    "gpu.info",
    "settings.broadcast",
    "session.info",
    "session.switchShell",
    "subsurface.attach",
    "subsurface.cmd",
    "subsurface.status",
    "subsurface.detach",
    "state.save",
    "state.load",
    "lifecycle.setKeepAlive",
    "term.spawn",
    "term.write",
    "term.resize",
    "term.close",
    "net.info",
    "net.probe",
    "net.fetch",
    "ws.connect",
    "ws.send",
    "ws.poll",
    "ws.close",
    "sse.open",
    "sse.poll",
    "sse.close",
    "wifi.state",
    "wifi.scan",
    "wifi.list",
    "wifi.connect",
    "wifi.disconnect",
    "bt.state",
    "bt.devices",
    "bt.cmd",
];

/// A service call from the app, waiting for the runtime loop.
pub struct ServiceRequest {
    /// The service name (without [`PREFIX`]).
    pub name: &'static str,
    /// The call to answer.
    pub call: HostCall,
}

/// Routes every service in [`SERVICES`] on `channel` to `tx`, waking the runtime loop.
pub fn register(
    channel: &HostChannel,
    tx: &Sender<ServiceRequest>,
    wake: &Arc<dyn Fn() + Send + Sync>,
) {
    for &name in SERVICES {
        let tx = tx.clone();
        let wake = wake.clone();
        channel.handle(format!("{PREFIX}{name}"), move |call: HostCall| {
            if tx.send(ServiceRequest { name, call }).is_ok() {
                wake();
            }
        });
    }
}
