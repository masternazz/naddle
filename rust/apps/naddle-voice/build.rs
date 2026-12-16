//! Gives the program its icon, and the name Windows shows in Task Manager and on notifications.

fn main() {
    let icon = "../../../studio/src-tauri/icons/icon.ico";
    println!("cargo:rerun-if-changed={icon}");
    println!("cargo:rerun-if-changed=build.rs");
    let version = env!("CARGO_PKG_VERSION");
    let numbers = version.replace('.', ",");
    let script = format!(
        r#"1 ICON "{icon}"
1 VERSIONINFO
FILEVERSION {numbers},0
PRODUCTVERSION {numbers},0
BEGIN
  BLOCK "StringFileInfo"
  BEGIN
    BLOCK "040904B0"
    BEGIN
      VALUE "FileDescription", "Naddle Voice clipping"
      VALUE "ProductName", "Naddle Voice clipping"
      VALUE "FileVersion", "{version}"
      VALUE "ProductVersion", "{version}"
    END
  END
  BLOCK "VarFileInfo"
  BEGIN
    VALUE "Translation", 0x0409, 0x04B0
  END
END
"#
    );
    let path = std::path::Path::new(&std::env::var_os("OUT_DIR").unwrap()).join("naddle-voice.rc");
    std::fs::write(&path, script).unwrap();
    embed_resource::compile(path, embed_resource::NONE)
        .manifest_required()
        .unwrap();
}
