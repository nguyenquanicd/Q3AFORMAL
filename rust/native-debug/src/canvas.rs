//! Native GDI painter for the platform-neutral waveform view.

use crate::waveform::{Level, Viewport, Waveform};
use std::ptr::null_mut;
use windows_sys::Win32::Foundation::{COLORREF, POINT, RECT};
use windows_sys::Win32::Graphics::Gdi::*;

const BACKGROUND: COLORREF = rgb(248, 246, 252);
const GRID: COLORREF = rgb(219, 211, 230);
const LABEL: COLORREF = rgb(46, 31, 61);
const DIGITAL: COLORREF = rgb(97, 44, 152);
const UNKNOWN: COLORREF = rgb(170, 63, 0);
const IMPEDANCE: COLORREF = rgb(0, 109, 122);
const CANDIDATE: COLORREF = rgb(190, 43, 72);
const CURSOR: COLORREF = rgb(41, 79, 173);
const MARKER: COLORREF = rgb(126, 79, 20);
const FIRST_ROW: i32 = 30;
const ROW_HEIGHT: i32 = 23;
const LOGO: &[u8] = include_bytes!("../../../q3aformal/prototype/source/bundle/q3aformal_logo.bmp");

const fn rgb(red: u8, green: u8, blue: u8) -> COLORREF {
    red as u32 | (green as u32) << 8 | (blue as u32) << 16
}

struct Canvas(HDC);

impl Canvas {
    fn text(&self, x: i32, y: i32, color: COLORREF, text: &str) {
        let text: Vec<_> = text.encode_utf16().collect();
        if !text.is_empty() {
            // SAFETY: The DC is valid during painting. TextOutW receives a
            // valid pointer and uses the explicit length passed to it.
            unsafe {
                SetTextColor(self.0, color);
                TextOutW(self.0, x, y, text.as_ptr(), text.len() as i32);
            }
        }
    }

    fn line(&self, x1: i32, y1: i32, x2: i32, y2: i32, color: COLORREF) {
        let points = [POINT { x: x1, y: y1 }, POINT { x: x2, y: y2 }];
        // SAFETY: The protected paint scope has selected the borrowed DC pen.
        unsafe {
            SetDCPenColor(self.0, color);
            Polyline(self.0, points.as_ptr(), 2);
        }
    }
}

/// Paint a valid draw-item device context over the supplied control rectangle.
pub unsafe fn draw(
    dc: HDC,
    rect: RECT,
    waveform: Option<&Waveform>,
    focused: Option<&str>,
) -> bool {
    let saved = unsafe { SaveDC(dc) };
    if saved == 0 {
        return false;
    }
    // SAFETY: The caller supplies the owner-drawn control's current DC.
    unsafe {
        let brush = CreateSolidBrush(BACKGROUND);
        if brush.is_null() {
            RestoreDC(dc, saved);
            return false;
        }
        let filled = FillRect(dc, &rect, brush) != 0;
        DeleteObject(brush);
        if !filled {
            RestoreDC(dc, saved);
            return false;
        }
        SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
        SelectObject(dc, GetStockObject(DC_PEN));
        SetBkMode(dc, TRANSPARENT as i32);
    }
    let canvas = Canvas(dc);
    if let Some(waveform) = waveform {
        plot(&canvas, rect, waveform, focused);
    }
    unsafe { RestoreDC(dc, saved) != 0 }
}

/// Paint the embedded uncompressed 24-bit bitmap used by the reference GUI.
pub(super) unsafe fn draw_logo(dc: HDC, rect: RECT) -> bool {
    let field =
        |start| i32::from_le_bytes(LOGO[start..start + 4].try_into().expect("bitmap field"));
    let (offset, width, height) = (field(10) as usize, field(18), field(22));
    if LOGO.get(..2) != Some(b"BM")
        || field(14) != 40
        || field(26) != (24 << 16 | 1)
        || field(30) != 0
        || !(1..=4096).contains(&width)
        || !(1..=4096).contains(&height)
        || offset < 54
    {
        return false;
    }
    let stride = (width as usize * 3).next_multiple_of(4);
    if LOGO.len().saturating_sub(offset) != stride * height as usize {
        return false;
    }
    let target_height = (rect.bottom - rect.top).min((rect.right - rect.left) * height / width);
    if target_height <= 0 {
        return false;
    }
    let target_width = target_height * width / height;
    let info = BITMAPINFO {
        bmiHeader: BITMAPINFOHEADER {
            biSize: std::mem::size_of::<BITMAPINFOHEADER>() as u32,
            biWidth: width,
            biHeight: height,
            biPlanes: 1,
            biBitCount: 24,
            biCompression: BI_RGB,
            ..Default::default()
        },
        ..Default::default()
    };
    // SAFETY: The validated bitmap bytes and header outlive the GDI drawing call.
    let rows = unsafe {
        StretchDIBits(
            dc,
            rect.left,
            rect.top,
            target_width,
            target_height,
            0,
            0,
            width,
            height,
            LOGO[offset..].as_ptr().cast(),
            &info,
            DIB_RGB_COLORS,
            SRCCOPY,
        )
    };
    rows != 0 && rows != GDI_ERROR
}

fn plot_columns(rect: RECT) -> Option<(i32, i32)> {
    let width = rect.right - rect.left;
    let height = rect.bottom - rect.top;
    if width < 100 || height < 45 {
        return None;
    }
    let plot_start = rect.left + (width / 3).min(166);
    let plot_width = rect.right - 12 - plot_start;
    Some((plot_start, plot_width))
}

pub(super) fn frame_at_pixel(rect: RECT, view: Viewport, x: i32, y: i32) -> Option<u64> {
    let (plot_start, plot_width) = plot_columns(rect)?;
    if !(rect.left..rect.right).contains(&x) || !(rect.top + 24..rect.bottom).contains(&y) {
        return None;
    }
    let [start, _, end] = view.ticks();
    let count = end.checked_sub(start)?.checked_sub(1)?;
    // The endpoint is exclusive in Rust. Match C++'s inclusive sampled window
    // by clamping the pixel-derived offset to the last visible frame.
    let offset = (x - plot_start).clamp(0, plot_width) as u128;
    let frame = (offset * u128::from(end - start) / plot_width as u128) as u64;
    Some(start + frame.min(count))
}

pub(super) fn lane_at_pixel(rect: RECT, y: i32) -> Option<usize> {
    plot_columns(rect)?;
    let offset = y - rect.top - FIRST_ROW;
    let visible = ((rect.bottom - rect.top - FIRST_ROW - 3) / ROW_HEIGHT).max(0);
    (0..visible * ROW_HEIGHT)
        .contains(&offset)
        .then_some((offset / ROW_HEIGHT) as usize)
}

fn plot(canvas: &Canvas, rect: RECT, waveform: &Waveform, focused: Option<&str>) {
    let Some((plot_start, plot_width)) = plot_columns(rect) else {
        return;
    };
    let width = rect.right - rect.left;
    let height = rect.bottom - rect.top;
    let view = waveform.viewport();
    let visible = ((height - FIRST_ROW - 3) / ROW_HEIGHT).max(0) as usize;
    let hidden = waveform.omitted_tracks + waveform.tracks.len().saturating_sub(visible);
    let label_width = ((plot_start - rect.left - 14) / 7).max(1) as usize;
    if let Some(cursor) = waveform.session_cursor()
        && let Some(radix) = waveform.session_radix()
    {
        let cursor = shorten(&format!("Frame {cursor}"), label_width);
        canvas.text(rect.left + 8, rect.top + 1, LABEL, &cursor);
        let details = if hidden == 0 {
            radix.as_str().to_owned()
        } else {
            format!("{}  +{hidden}", radix.as_str())
        };
        canvas.text(
            rect.left + 8,
            rect.top + 15,
            LABEL,
            &shorten(&details, label_width),
        );
    } else {
        canvas.text(rect.left + 8, rect.top + 6, LABEL, &waveform.timescale);
        if hidden > 0 && width > 260 {
            canvas.text(
                rect.left + 58,
                rect.top + 6,
                LABEL,
                &format!("+{hidden} signals"),
            );
        }
    }
    let [start, middle, end] = view.ticks();
    let display_ticks = if start == end {
        vec![start]
    } else {
        vec![start, middle, end]
    };
    for (index, tick) in display_ticks.into_iter().enumerate() {
        let x = plot_start + view.x(tick, plot_width);
        canvas.line(x, rect.top + 24, x, rect.bottom - 1, GRID);
        if index != 1 || plot_width >= 200 {
            let label = format!("#{tick}");
            let text_x = if tick == end && tick != start {
                (x - label.len() as i32 * 7).max(plot_start)
            } else {
                x + 2
            };
            canvas.text(text_x, rect.top + 6, LABEL, &label);
        }
    }
    for (index, track) in waveform.tracks.iter().take(visible).enumerate() {
        let row = rect.top + FIRST_ROW + (index as i32 * ROW_HEIGHT);
        let label = shorten(&track.name, label_width);
        let active = focused == Some(track.name.as_str());
        canvas.text(
            rect.left + 8,
            row + 1,
            if active { CURSOR } else { LABEL },
            &label,
        );
        if active {
            canvas.line(
                rect.left + 4,
                row + 1,
                rect.left + 4,
                row + ROW_HEIGHT - 2,
                CURSOR,
            );
        }
        canvas.line(
            rect.left + 4,
            row + ROW_HEIGHT - 1,
            rect.right - 4,
            row + ROW_HEIGHT - 1,
            GRID,
        );
        let mut previous_y = None;
        for segment in track.segments(view, plot_width) {
            let level = segment.level();
            let left = plot_start + segment.start;
            let right = plot_start + segment.end;
            let (y, color) = match level {
                Level::Low => (row + 17, DIGITAL),
                Level::High => (row + 3, DIGITAL),
                Level::Unknown => (row + 10, UNKNOWN),
                Level::HighImpedance => (row + 10, IMPEDANCE),
                Level::Bus => (row + 10, DIGITAL),
            };
            if let Some(previous) = previous_y {
                canvas.line(left, previous, left, y, color);
            }
            match level {
                Level::Unknown | Level::HighImpedance => {
                    let dash = if level == Level::Unknown { 6 } else { 2 };
                    let mut x = left;
                    while x < right {
                        canvas.line(x, y, (x + dash).min(right), y, color);
                        x += dash + 3;
                    }
                    if right - left >= 18 {
                        canvas.text(
                            left + 3,
                            row - 3,
                            color,
                            if level == Level::Unknown { "X" } else { "Z" },
                        );
                    }
                }
                Level::Bus => {
                    canvas.line(left, row + 3, right, row + 3, color);
                    canvas.line(left, row + 17, right, row + 17, color);
                    if right - left >= 23 {
                        let bits = shorten(segment.bits, ((right - left - 8) / 7) as usize);
                        canvas.text(left + 4, row + 4, color, &bits);
                    }
                }
                _ => canvas.line(left, y, right, y, color),
            }
            previous_y = Some(y);
        }
    }
    if let Some((_, _, candidate)) = waveform.indexed_identity()
        && view.contains(candidate)
    {
        let x = plot_start + view.x(candidate, plot_width);
        canvas.line(x, rect.top + 24, x, rect.bottom - 1, CANDIDATE);
        canvas.text(x + 3, rect.top + 18, CANDIDATE, "Candidate");
    }
    for &marker in waveform.session_markers() {
        if view.contains(marker) {
            let x = plot_start + view.x(marker, plot_width);
            canvas.line(x, rect.top + 24, x, rect.top + FIRST_ROW, MARKER);
            canvas.line(x - 3, rect.top + 24, x + 3, rect.top + 24, MARKER);
        }
    }
    if let Some(cursor) = waveform.session_cursor()
        && view.contains(cursor)
    {
        let x = plot_start + view.x(cursor, plot_width);
        canvas.line(x, rect.top + FIRST_ROW, x, rect.bottom - 1, CURSOR);
    }
}

fn shorten(value: &str, count: usize) -> String {
    if let Some((end, _)) = value.char_indices().nth(count) {
        format!("{}…", &value[..end])
    } else {
        value.to_owned()
    }
}

/// Render onto an off-screen DC and verify the trace painter wrote real pixels.
pub unsafe fn smoke(render: impl FnOnce(HDC, RECT) -> bool) -> Result<(), String> {
    const WIDTH: i32 = 420;
    const HEIGHT: i32 = 230;
    // SAFETY: The DC, compatible screen bitmap, and their handles are locally
    // owned. Restore the selected bitmap before freeing it.
    unsafe {
        let screen = GetDC(null_mut());
        if screen.is_null() {
            return Err("Could not acquire a screen DC for waveform smoke".into());
        }
        let dc = CreateCompatibleDC(screen);
        let bitmap = CreateCompatibleBitmap(screen, WIDTH, HEIGHT);
        ReleaseDC(null_mut(), screen);
        if dc.is_null() || bitmap.is_null() {
            if !dc.is_null() {
                DeleteDC(dc);
            }
            if !bitmap.is_null() {
                DeleteObject(bitmap);
            }
            return Err("Could not create the waveform smoke surface".into());
        }
        let previous = SelectObject(dc, bitmap);
        let rect = RECT {
            left: 0,
            top: 0,
            right: WIDTH,
            bottom: HEIGHT,
        };
        let rendered = render(dc, rect);
        let mut data_pixel = false;
        for y in FIRST_ROW..HEIGHT {
            for x in WIDTH / 3 + 2..WIDTH - 1 {
                let pixel = GetPixel(dc, x, y);
                if [DIGITAL, UNKNOWN, IMPEDANCE].contains(&pixel) {
                    data_pixel = true;
                    break;
                }
            }
            if data_pixel {
                break;
            }
        }
        SelectObject(dc, previous);
        DeleteObject(bitmap);
        DeleteDC(dc);
        if rendered && data_pixel {
            Ok(())
        } else {
            Err("Waveform canvas did not paint a digital trace".into())
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use q3aformal_waveform::import_vcd;

    #[test]
    fn waveform_hit_test_uses_drawn_plot_and_last_inclusive_sample() {
        let trace = import_vcd(
            concat!(
                "$timescale 1ps $end\n$var wire 1 ! sig $end\n",
                "$enddefinitions $end\n#10\n0!\n#11\n1!\n#12\n0!\n#13\n1!\n",
            )
            .as_bytes(),
        )
        .unwrap();
        let wave = Waveform::from_vcd(&trace).unwrap();
        let view = wave.viewport();
        let bounds = RECT {
            left: 20,
            top: 10,
            right: 322,
            bottom: 110,
        };
        let (start, width) = plot_columns(bounds).unwrap();
        assert_eq!(view.ticks(), [10, 12, 14]);
        assert_eq!(frame_at_pixel(bounds, view, bounds.left, 34), Some(10));
        assert_eq!(
            frame_at_pixel(bounds, view, start + width / 2, 34),
            Some(12)
        );
        assert_eq!(frame_at_pixel(bounds, view, start + width, 34), Some(13));
        assert_eq!(frame_at_pixel(bounds, view, start, 33), None);
        assert_eq!(frame_at_pixel(bounds, view, bounds.right, 34), None);
    }
}
