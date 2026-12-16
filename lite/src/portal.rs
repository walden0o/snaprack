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


// ---------------------------------------------------------------------------
// xdg-desktop-portal GlobalShortcuts (Wayland global hotkey)
// ---------------------------------------------------------------------------

fn sender_prefix(conn: &Connection) -> String {
    conn.unique_name()
        .map(|n| n.to_string())
        .unwrap_or_default()
        .trim_start_matches(':')
        .replace('.', "_")
}

fn request_path(sender: &str, token: &str) -> String {
    format!("/org/freedesktop/portal/desktop/request/{sender}/{token}")
}

fn wait_response(signals: &mut zbus::blocking::SignalIterator<'_>) -> Result<HashMap<String, OwnedValue>, String> {
    for msg in signals {
        let (code, results): (u32, HashMap<String, OwnedValue>) = msg
            .body()
            .map_err(|e| format!("portal response body: {e}"))?;
        if code != 0 {
            return Err(format!("portal response code {code}"));
        }
        return Ok(results);
    }
    Err("portal closed without a response".into())
}

/// Register one global shortcut through the GlobalShortcuts portal and call
/// `on_activated` each time the desktop fires it.
pub fn global_shortcut_loop(id: &str, description: &str, on_activated: impl Fn()) -> Result<(), String> {
    let conn = Connection::session().map_err(|e| format!("session bus: {e}"))?;
    let sender = sender_prefix(&conn);
    let pid = std::process::id();

    // 1) CreateSession
    let tok1 = format!("gsess{pid}");
    let req1 = request_path(&sender, &tok1);
    let req1_proxy = Proxy::new(&conn, "org.freedesktop.portal.Desktop", req1.as_str(),
                                 "org.freedesktop.portal.Request")
        .map_err(|e| format!("request proxy: {e}"))?;
    let mut sig1 = req1_proxy.receive_signal("Response").map_err(|e| format!("subscribe: {e}"))?;
    let mut opts: HashMap<&str, Value> = HashMap::new();
    opts.insert("handle_token", Value::from(tok1.clone()));
    opts.insert("session_handle_token", Value::from(format!("ssess{pid}")));
    conn.call_method(
        Some("org.freedesktop.portal.Desktop"),
        "/org/freedesktop/portal/desktop",
        Some("org.freedesktop.portal.GlobalShortcuts"),
        "CreateSession",
        &(opts,),
    )
    .map_err(|e| format!("CreateSession: {e}"))?;
    let mut res1 = wait_response(&mut sig1)?;
    let session: String = res1
        .remove("session_handle")
        .ok_or_else(|| "no session_handle".to_string())?
        .try_into()
        .map_err(|e: zbus::zvariant::Error| format!("session_handle: {e}"))?;

    // 2) BindShortcuts
    let tok2 = format!("gbind{pid}");
    let req2 = request_path(&sender, &tok2);
    let req2_proxy = Proxy::new(&conn, "org.freedesktop.portal.Desktop", req2.as_str(),
                                 "org.freedesktop.portal.Request")
        .map_err(|e| format!("request proxy: {e}"))?;
    let mut sig2 = req2_proxy.receive_signal("Response").map_err(|e| format!("subscribe: {e}"))?;
    let mut sopts: HashMap<&str, Value> = HashMap::new();
    sopts.insert("description", Value::from(description.to_string()));
    let shortcuts: Vec<(String, HashMap<&str, Value>)> = vec![(id.to_string(), sopts)];
    let mut bopts: HashMap<&str, Value> = HashMap::new();
    bopts.insert("handle_token", Value::from(tok2.clone()));
    let session_obj = OwnedObjectPath::try_from(session.clone())
        .map_err(|e| format!("session path: {e}"))?;
    conn.call_method(
        Some("org.freedesktop.portal.Desktop"),
        "/org/freedesktop/portal/desktop",
        Some("org.freedesktop.portal.GlobalShortcuts"),
        "BindShortcuts",
        &(session_obj, shortcuts, "", bopts),
    )
    .map_err(|e| format!("BindShortcuts: {e}"))?;
    let _res2 = wait_response(&mut sig2)?;

    // 3) Wait for Activated(session, shortcut_id, timestamp, options)
    let session_proxy = Proxy::new(&conn, "org.freedesktop.portal.Desktop", session.as_str(),
                                   "org.freedesktop.portal.GlobalShortcuts")
        .map_err(|e| format!("session proxy: {e}"))?;
    let sig3 = session_proxy.receive_signal("Activated").map_err(|e| format!("subscribe: {e}"))?;
    for msg in sig3 {
        if let Ok((_s, sid, _ts, _opts)) =
            msg.body::<(OwnedObjectPath, String, u64, HashMap<String, OwnedValue>)>()
        {
            if sid == id {
                on_activated();
            }
        }
    }
    Ok(())
}

struct MockGlobalShortcuts {
    conn: Connection,
}

fn emit_response(conn: &Connection, path: &str, results: HashMap<&str, Value>) {
    let _ = conn.emit_signal(
        None::<&str>,
        path,
        "org.freedesktop.portal.Request",
        "Response",
        &(0u32, results),
    );
}

#[zbus::dbus_interface(name = "org.freedesktop.portal.GlobalShortcuts")]
impl MockGlobalShortcuts {
    fn create_session(
        &self,
        #[zbus(header)] hdr: zbus::MessageHeader<'_>,
        mut options: HashMap<String, OwnedValue>,
    ) -> OwnedObjectPath {
        let sender = hdr.sender().ok().flatten().map(|u| u.to_string()).unwrap_or_default();
        let sender = sender.trim_start_matches(':').replace('.', "_");
        let tok = options
            .remove("handle_token")
            .and_then(|v| <String>::try_from(v).ok())
            .unwrap_or_else(|| "t".to_string());
        let stok = options
            .remove("session_handle_token")
            .and_then(|v| <String>::try_from(v).ok())
            .unwrap_or_else(|| "s".to_string());
        let session = format!("/org/freedesktop/portal/desktop/session/{sender}/{stok}");
        let req = format!("/org/freedesktop/portal/desktop/request/{sender}/{tok}");
        let mut results: HashMap<&str, Value> = HashMap::new();
        results.insert("session_handle", Value::from(session));
        emit_response(&self.conn, &req, results);
        OwnedObjectPath::try_from(req).expect("request path")
    }

    fn bind_shortcuts(
        &self,
        #[zbus(header)] hdr: zbus::MessageHeader<'_>,
        session: OwnedObjectPath,
        shortcuts: Vec<(String, HashMap<String, OwnedValue>)>,
        _parent_window: &str,
        mut options: HashMap<String, OwnedValue>,
    ) -> OwnedObjectPath {
        let sender = hdr.sender().ok().flatten().map(|u| u.to_string()).unwrap_or_default();
        let sender = sender.trim_start_matches(':').replace('.', "_");
        let tok = options
            .remove("handle_token")
            .and_then(|v| <String>::try_from(v).ok())
            .unwrap_or_else(|| "t".to_string());
        let req = format!("/org/freedesktop/portal/desktop/request/{sender}/{tok}");
        let mut results: HashMap<&str, Value> = HashMap::new();
        emit_response(&self.conn, &req, results);
        // Later fire Activated for the bound shortcut, so tests can see it.
        if let Some((id, _)) = shortcuts.first().cloned() {
            let conn = self.conn.clone();
            let sess = session.to_string();
            std::thread::spawn(move || {
                std::thread::sleep(std::time::Duration::from_millis(500));
                let mut o: HashMap<&str, Value> = HashMap::new();
                o.insert("test", Value::from(true));
                let _ = conn.emit_signal(
                    None::<&str>,
                    sess.as_str(),
                    "org.freedesktop.portal.GlobalShortcuts",
                    "Activated",
                    &(session, id, 0u64, o),
                );
            });
        }
        OwnedObjectPath::try_from(req).expect("request path")
    }
}

pub fn run_mock_global_shortcuts() -> Result<(), String> {
    let conn = Connection::session().map_err(|e| format!("session bus: {e}"))?;
    conn.request_name("org.freedesktop.portal.Desktop")
        .map_err(|e| format!("request name: {e}"))?;
    conn.object_server()
        .at(
            "/org/freedesktop/portal/desktop",
            MockGlobalShortcuts { conn: conn.clone() },
        )
        .map_err(|e| format!("serve: {e}"))?;
    eprintln!("mock global shortcuts: ready");
    loop {
        std::thread::sleep(std::time::Duration::from_secs(3600));
    }
}
