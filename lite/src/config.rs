// Minimal reader for SnapRack's snaprack.ini (QSettings INI layout).

use std::collections::HashMap;
use std::env;
use std::fs;
use std::path::PathBuf;

pub struct Config {
    sections: HashMap<String, HashMap<String, String>>,
}

pub fn config_path() -> PathBuf {
    let base = env::var_os("XDG_CONFIG_HOME")
        .map(PathBuf::from)
        .unwrap_or_else(|| {
            PathBuf::from(env::var_os("HOME").unwrap_or_default()).join(".config")
        });
    base.join("snaprack").join("snaprack.ini")
}

impl Config {
    pub fn load() -> Self {
        let mut sections: HashMap<String, HashMap<String, String>> = HashMap::new();
        if let Ok(text) = fs::read_to_string(config_path()) {
            let mut current = String::from("General");
            for line in text.lines() {
                let line = line.trim();
                if line.is_empty() || line.starts_with('#') || line.starts_with(';') {
                    continue;
                }
                if let Some(rest) = line.strip_prefix('[') {
                    if let Some(name) = rest.strip_suffix(']') {
                        current = name.to_string();
                        continue;
                    }
                }
                if let Some((k, v)) = line.split_once('=') {
                    sections
                        .entry(current.clone())
                        .or_default()
                        .insert(k.trim().to_string(), v.trim().to_string());
                }
            }
        }
        Config { sections }
    }

    pub fn value(&self, section: &str, key: &str) -> Option<&str> {
        self.sections.get(section)?.get(key).map(String::as_str)
    }

    pub fn bool_value(&self, section: &str, key: &str, default: bool) -> bool {
        match self.value(section, key) {
            Some("true") => true,
            Some("false") => false,
            _ => default,
        }
    }
}

/// Replace (or append) a boolean key in the INI file, keeping everything
/// else intact.
pub fn set_bool(section: &str, key: &str, value: bool) {
    let path = config_path();
    let text = fs::read_to_string(&path).unwrap_or_default();
    let mut lines: Vec<String> = text.lines().map(String::from).collect();

    // Locate the section header and where its body ends.
    let header = format!("[{section}]");
    let header_idx = lines.iter().position(|l| l.trim() == header);
    let value_line = format!("{key}={}", if value { "true" } else { "false" });
    if let Some(h) = header_idx {
        let end = lines
            .iter()
            .enumerate()
            .skip(h + 1)
            .find(|(_, l)| l.trim().starts_with('[') && l.trim().ends_with(']'))
            .map(|(i, _)| i)
            .unwrap_or(lines.len());
        let existing = (h + 1..end).find(|&i| {
            lines[i]
                .split_once('=')
                .map(|(k, _)| k.trim() == key)
                .unwrap_or(false)
        });
        match existing {
            Some(i) => lines[i] = value_line,
            None => {
                // Insert right after the last non-empty line of the section.
                let mut at = end;
                while at > h + 1 && lines[at - 1].trim().is_empty() {
                    at -= 1;
                }
                lines.insert(at, value_line);
            }
        }
    } else {
        if !lines.is_empty() && !lines.last().map(|l| l.trim().is_empty()).unwrap_or(true) {
            lines.push(String::new());
        }
        lines.push(header);
        lines.push(value_line);
    }

    if let Some(parent) = path.parent() {
        let _ = fs::create_dir_all(parent);
    }
    let _ = fs::write(&path, lines.join("\n") + "\n");
}
