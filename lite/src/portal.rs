// M5-c: Wayland capture through the xdg-desktop-portal Screenshot API (zbus).
//
// Portal protocol: call org.freedesktop.portal.Screenshot.Screenshot("", opts)
// -> request object; the portal then emits Response(code, results{a{sv}}) on
// the request path. We pre-subscribe to the predicted request path (from the
// handle_token) and read results["uri"].

use std::collections::HashMap;

use zbus::blocking::{Connection, Proxy};
use zbus::zvariant::{OwnedObjectPath, OwnedValue, Value};

pub fn screenshot() -> Result<String, String> {
    let conn = Connection::session().map_err(|e| format!("session bus: {e}"))?;
    let token = format!("snapracklite{}", std::process::id());
    let unique = conn.unique_name().map(|n| n.to_string()).unwrap_or_default();
    let sender = unique.trim_start_matches(':').replace('.', "_");
    let req_path = format!("/org/freedesktop/portal/desktop/request/{sender}/{token}");

    let req = Proxy::new(
        &conn,
        "org.freedesktop.portal.Desktop",
        req_path.as_str(),
        "org.freedesktop.portal.Request",
    )
    .map_err(|e| format!("request proxy: {e}"))?;
    let signals = req
        .receive_signal("Response")
        .map_err(|e| format!("subscribe: {e}"))?;

    let desk = Proxy::new(
        &conn,
        "org.freedesktop.portal.Desktop",
        "/org/freedesktop/portal/desktop",
        "org.freedesktop.portal.Screenshot",
    )
    .map_err(|e| format!("portal proxy: {e}"))?;

    let mut options: HashMap<&str, Value> = HashMap::new();
    options.insert("handle_token", Value::from(token.clone()));
    options.insert("interactive", Value::from(true));
    let _reply: OwnedObjectPath = desk
        .call("Screenshot", &("", options))
        .map_err(|e| format!("portal screenshot call: {e}"))?;

    for msg in signals {
        let (code, mut results): (u32, HashMap<String, OwnedValue>) =
            msg.body().map_err(|e| format!("portal response body: {e}"))?;
        if code != 0 {
            return Err(format!("portal response code {code}"));
        }
        let uri_val = results
            .remove("uri")
            .ok_or_else(|| "portal response has no uri".to_string())?;
        let uri: String = uri_val
            .try_into()
            .map_err(|e: zbus::zvariant::Error| format!("uri not a string: {e}"))?;
        return Ok(uri_to_path(&uri));
    }
    Err("portal closed without a response".into())
}

fn uri_to_path(uri: &str) -> String {
    let raw = uri.strip_prefix("file://").unwrap_or(uri);
    let mut out = Vec::with_capacity(raw.len());
    let b = raw.as_bytes();
    let mut i = 0;
    while i < b.len() {
        if b[i] == b'%' && i + 2 < b.len() {
            if let Ok(v) = u8::from_str_radix(&raw[i + 1..i + 3], 16) {
                out.push(v);
                i += 3;
                continue;
            }
        }
        out.push(b[i]);
        i += 1;
    }
    String::from_utf8_lossy(&out).into_owned()
}

// ---------------------------------------------------------------------------
// Build-time/test helper: a fake xdg-desktop-portal Screenshot service.
// ---------------------------------------------------------------------------

struct MockScreenshot {
    conn: Connection,
}

#[zbus::dbus_interface(name = "org.freedesktop.portal.Screenshot")]
impl MockScreenshot {
    fn screenshot(
        &self,
        #[zbus(header)] hdr: zbus::MessageHeader<'_>,
        _parent_window: &str,
        mut options: HashMap<String, OwnedValue>,
    ) -> OwnedObjectPath {
        let token = options
            .remove("handle_token")
            .and_then(|v| <String>::try_from(v).ok())
            .unwrap_or_else(|| "t".to_string());
        let sender = hdr
            .sender()
            .ok()
            .flatten()
            .map(|u| u.to_string())
            .unwrap_or_default()
            .trim_start_matches(':')
            .replace('.', "_");
        let path = format!("/org/freedesktop/portal/desktop/request/{sender}/{token}");
        let file = std::env::var("MOCK_PORTAL_FILE")
            .unwrap_or_else(|_| "/tmp/mock-portal-shot.png".to_string());
        let mut results: HashMap<&str, Value> = HashMap::new();
        results.insert("uri", Value::from(format!("file://{file}")));
        let _ = self.conn.emit_signal(
            None::<&str>,
            path.as_str(),
            "org.freedesktop.portal.Request",
            "Response",
            &(0u32, results),
        );
        OwnedObjectPath::try_from(path).expect("request path")
    }
}

pub fn run_mock_portal() -> Result<(), String> {
    let conn = Connection::session().map_err(|e| format!("session bus: {e}"))?;
    conn.request_name("org.freedesktop.portal.Desktop")
        .map_err(|e| format!("request name: {e}"))?;
    conn.object_server()
        .at(
            "/org/freedesktop/portal/desktop",
            MockScreenshot { conn: conn.clone() },
        )
        .map_err(|e| format!("serve: {e}"))?;
    eprintln!("mock portal: ready");
    loop {
        std::thread::sleep(std::time::Duration::from_secs(3600));
    }
}
