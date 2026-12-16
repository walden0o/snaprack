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
