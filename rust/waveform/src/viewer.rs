//! Self-contained display template shared by Rust's ordinary VCD viewer.

use crate::{VcdTrace, write_import_json};
use std::io::{self, Write};

/// Write the released external VCD viewer for an already parsed display trace.
/// Imported data is embedded as escaped JSON and displayed through DOM text nodes.
pub fn write_vcd_viewer(mut output: impl Write, trace: &VcdTrace) -> io::Result<()> {
    if trace.signals.is_empty() || trace.samples.is_empty() {
        return Err(io::Error::new(
            io::ErrorKind::InvalidData,
            "VCD viewer requires a nonempty trace",
        ));
    }
    // The C++ raw literals normalize source line terminators to LF.
    let template = include_str!("viewer.html");
    let (before, after) = template
        .split_once("@Q3A_VCD_DATA@\n")
        .or_else(|| template.split_once("@Q3A_VCD_DATA@\r\n"))
        .expect("the VCD template has one data slot");
    write_template(&mut output, before)?;
    write_import_json(&mut output, trace)?;
    output.write_all(b"\n")?;
    write_template(&mut output, after)
}

fn write_template(output: &mut impl Write, template: &str) -> io::Result<()> {
    if template.contains("\r\n") {
        output.write_all(template.replace("\r\n", "\n").as_bytes())
    } else {
        output.write_all(template.as_bytes())
    }
}
