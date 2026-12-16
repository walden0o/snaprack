// M3-b: StatusNotifierItem tray icon over D-Bus (zbus), no toolkit.
//
// Registers org.kde.StatusNotifierItem-<pid>-1 and tells the
// StatusNotifierWatcher about it. The thread keeps the blocking zbus
// connection alive for the daemon's lifetime.

use std::collections::HashMap;
use std::thread;
use std::time::Duration;

use zbus::blocking::{Connection, Proxy};
use zbus::dbus_interface;
use zbus::zvariant::{ObjectPath, Value};

pub fn spawn() {
    thread::spawn(|| {
        if let Err(err) = run() {
            eprintln!("tray: {err}");
        }
    });
}

fn run() -> Result<(), Box<dyn std::error::Error>> {
    let pid = std::process::id();
    let service = format!("org.kde.StatusNotifierItem-{pid}-1");
    let conn = Connection::session()?;
    conn.request_name(service.as_str())?;
    conn.object_server()
        .at("/StatusNotifierItem", TrayItem)?;
    conn.object_server().at("/MenuBar", MenuBar)?;
    eprintln!("tray: registered {service}");

    let watcher = Proxy::new(
        &conn,
        "org.kde.StatusNotifierWatcher",
        "/StatusNotifierWatcher",
        "org.kde.StatusNotifierWatcher",
    );
    match watcher {
        Ok(w) => {
            let r: zbus::Result<()> = w.call("RegisterStatusNotifierItem", &service.as_str());
            if let Err(err) = r {
                eprintln!("tray: watcher registration failed: {err}");
            } else {
                eprintln!("tray: registered with the watcher");
            }
        }
        Err(err) => eprintln!("tray: no watcher: {err}"),
    }

    loop {
        thread::sleep(Duration::from_secs(3600));
    }
}

fn spawn_gui() {
    spawn_subcommand("gui");
}

fn spawn_subcommand(arg: &str) {
    if let Ok(exe) = std::env::current_exe() {
        let _ = std::process::Command::new(exe).arg(arg).spawn();
    }
}

struct TrayItem;

#[dbus_interface(name = "org.kde.StatusNotifierItem")]
impl TrayItem {
    #[dbus_interface(property)]
    fn category(&self) -> &str {
        "ApplicationStatus"
    }

    #[dbus_interface(property)]
    fn id(&self) -> &str {
        "snaprack-lite"
    }

    #[dbus_interface(property)]
    fn title(&self) -> &str {
        "SnapRack Lite"
    }

    #[dbus_interface(property)]
    fn status(&self) -> &str {
        "Active"
    }

    #[dbus_interface(property)]
    fn icon_name(&self) -> &str {
        "camera-photo"
    }

    #[dbus_interface(property)]
    fn icon_theme_path(&self) -> &str {
        ""
    }

    #[dbus_interface(property)]
    fn item_is_menu(&self) -> bool {
        true
    }

    #[dbus_interface(property)]
    fn menu(&self) -> ObjectPath<'static> {
        ObjectPath::from_static_str("/MenuBar").expect("valid path")
    }

    fn activate(&self, _x: i32, _y: i32) {
        spawn_gui();
    }

    fn secondary_activate(&self, _x: i32, _y: i32) {}

    fn context_menu(&self, _x: i32, _y: i32) {
        spawn_gui();
    }

    fn scroll(&self, _delta: i32, _orientation: &str) {}
}

fn menu_item(id: i32, label: &str) -> Value<'static> {
    let mut props: HashMap<String, Value<'static>> = HashMap::new();
    props.insert("label".into(), Value::from(label.to_owned()));
    props.insert("enabled".into(), Value::from(true));
    props.insert("visible".into(), Value::from(true));
    Value::new((id, props, Vec::<Value<'static>>::new()))
}

struct MenuBar;

#[dbus_interface(name = "com.canonical.dbusmenu")]
impl MenuBar {
    #[dbus_interface(property)]
    fn version(&self) -> u32 {
        3
    }

    #[dbus_interface(property)]
    fn status(&self) -> &str {
        "normal"
    }

    #[dbus_interface(property)]
    fn text_direction(&self) -> &str {
        "ltr"
    }

    fn get_layout(
        &self,
        parent_id: i32,
        _recursion_depth: i32,
        _property_names: Vec<&str>,
    ) -> (u32, (i32, HashMap<String, Value<'static>>, Vec<Value<'static>>)) {
        let mut root_props: HashMap<String, Value<'static>> = HashMap::new();
        root_props.insert("children-display".into(), Value::from("submenu"));
        let children = if parent_id == 0 {
            vec![
                menu_item(1, "Capture"),
                menu_item(3, "Settings"),
                menu_item(2, "Quit"),
            ]
        } else {
            Vec::new()
        };
        (1u32, (parent_id, root_props, children))
    }

    fn get_group_properties(
        &self,
        _ids: Vec<i32>,
        _property_names: Vec<&str>,
    ) -> Vec<(i32, HashMap<String, Value<'static>>)> {
        Vec::new()
    }

    fn event(&self, id: i32, event_id: &str, _data: Value<'_>, _timestamp: u32) {
        if event_id == "clicked" {
            match id {
                1 => spawn_subcommand("gui"),
                3 => spawn_subcommand("config"),
                2 => std::process::exit(0),
                _ => {}
            }
        }
    }

    fn about_to_show(&self, _id: i32) -> bool {
        false
    }

    fn about_to_show_group(&self, _ids: Vec<i32>) -> (Vec<i32>, Vec<i32>) {
        (Vec::new(), Vec::new())
    }
}
