//! End-to-end tests verifying `nsh-platform-ewokos` renders arbitrary pixel GUI
//! layouts (shadows, rounded cards, borders, gradients, multi-size typography,
//! hit-tested clicks, `<TextInput>` editing, and `<ScrollView>` scrolling) with
//! zero TUI / terminal grid involvement.

use std::sync::{Arc, Mutex};

use nsh_core::{EdgeInsets, NO_NATIVE_HEADER, NodeId, Points, ROOT_ID, Size, platform::ColorScheme};
use nsh_engine::{App, Bundle, CacheOptions, EngineConfig, EngineControl, LocalEngine};
use nsh_platform_ewokos::{
    DEFAULT_FONT_SCALE, DrawCmd, EwokTextEngine, ImageTable, InputController, KeyAction,
    PaintedFrame, PointerAction, SourceImageCache, TreeSink, ViewTree, WireModifiers,
    ewokos_environment, paint_root,
};

fn find_text_xy(frame: &PaintedFrame, label: &str) -> Option<(i32, i32)> {
    frame.ops.iter().find_map(|op| match op {
        DrawCmd::Text { x, y, text, .. } if text.as_ref() == label => Some((*x, *y)),
        _ => None,
    })
}

fn has_text(frame: &PaintedFrame, label: &str) -> bool {
    find_text_xy(frame, label).is_some()
}

fn all_texts(frame: &PaintedFrame) -> Vec<&str> {
    frame
        .ops
        .iter()
        .filter_map(|op| match op {
            DrawCmd::Text { text, .. } => Some(text.as_ref()),
            _ => None,
        })
        .collect()
}

fn max_rect_extents(frame: &PaintedFrame) -> (i32, i32) {
    let mut max_r = 0i32;
    let mut max_b = 0i32;
    for op in &frame.ops {
        match op {
            DrawCmd::Rect { x, y, w, h, .. }
            | DrawCmd::Gradient { x, y, w, h, .. }
            | DrawCmd::Border { x, y, w, h, .. } => {
                max_r = max_r.max(*x + *w);
                max_b = max_b.max(*y + *h);
            }
            _ => {}
        }
    }
    (max_r, max_b)
}

#[test]
fn pixel_gui_mounts_paints_and_handles_click_input_and_scroll() {
    let source = r##"
import { mount, Scroll, signal, Text, View } from "nsh";
import { Button, Input } from "nsh/base";

function App() {
  const count = signal(0);
  const note = signal("");
  const submitted = signal("");
  return (
    <View style={{ flex: 1, backgroundColor: "#0c111b", padding: 24, gap: 16 }}>
      <View
        style={{
          backgroundColor: "#141c2b",
          borderRadius: 16,
          borderWidth: 1,
          borderColor: "#26334a",
          boxShadow: "0 10 24 rgba(0, 0, 0, 0.45)",
          backgroundImage: "linear-gradient(135deg, #1b2840, #131c2c)",
          padding: 20,
          gap: 10,
        }}
      >
        <Text style={{ fontSize: 11, fontWeight: "700", color: "#5ea0ff" }}>
          PIXEL GUI
        </Text>
        <Text style={{ fontSize: 28, fontWeight: "700", color: "#eef4ff" }}>
          {"Count: " + count()}
        </Text>
        <Button
          onPress={() => count.set(count() + 1)}
          style={{
            backgroundColor: "#4f8cff",
            borderRadius: 10,
            height: 40,
            width: 140,
            alignItems: "center",
            justifyContent: "center",
          }}
        >
          <Text style={{ fontSize: 15, fontWeight: "700", color: "#ffffff" }}>
            Increment
          </Text>
        </Button>
      </View>

      <Input
        value={note()}
        onChange={({ value }: { value: string }) => note.set(value)}
        onSubmit={({ text }: { text: string }) => submitted.set(text)}
        placeholder="Type note"
        style={{
          height: 40,
          backgroundColor: "#141c2b",
          borderRadius: 8,
          borderWidth: 1,
          borderColor: "#2b3b54",
          paddingHorizontal: 12,
          color: "#eef4ff",
          fontSize: 14,
        }}
      />
      <Text style={{ fontSize: 13, color: "#9fb0c7" }}>{() => `Draft: ${note()}`}</Text>
      <Text style={{ fontSize: 13, color: "#9fb0c7" }}>{() => `Submitted: ${submitted()}`}</Text>

      <Scroll style={{ height: 120, backgroundColor: "#121a28", borderRadius: 12 }}>
        <View style={{ height: 360, padding: 12, gap: 48 }}>
          <Text style={{ fontSize: 13, color: "#9fb0c7" }}>Scrollable top</Text>
          <Text style={{ fontSize: 13, color: "#9fb0c7" }}>Scrollable content</Text>
        </View>
      </Scroll>
    </View>
  );
}

mount(App);
"##;

    let tmp = std::env::temp_dir().join(format!(
        "nsh_ewokos_gui_test_{}.tsx",
        std::process::id()
    ));
    std::fs::write(&tmp, source).expect("write temp tsx");

    let built = nsh_bundler::bundle(&nsh_bundler::BundleOptions {
        entry: tmp.clone(),
        minify: false,
        development: true,
        split: false,
        ui_sets: nsh_base::registry()
            .sets()
            .into_iter()
            .map(Into::into)
            .collect(),
        app: nsh_bundler::AppInfo::default(),
        asset_root_from: None,
        validate_output: true,
        extension: None,
    })
    .expect("bundle test app");
    let _ = std::fs::remove_file(&tmp);

    let viewport = Size::new(Points(800.0), Points(600.0));
    let tree = Arc::new(Mutex::new(ViewTree::new(viewport)));
    let sink = TreeSink::new(tree.clone(), Arc::new(|| {}));
    let text_engine = EwokTextEngine::new(None);

    let mut cfg = EngineConfig::new(App::Js(Bundle::source(built.code)));
    cfg.viewport = viewport;
    cfg.environment = ewokos_environment(800, 600, ColorScheme::Dark);
    cfg.header_heights = NO_NATIVE_HEADER;
    cfg.ui_sets = vec![nsh_base::registry()];
    cfg.cache = CacheOptions::off();

    let mut engine =
        LocalEngine::start(cfg, text_engine.clone(), sink).expect("start LocalEngine");
    let control = engine.control();
    settle(&tree, &control, &mut engine);

    let mut src_images = SourceImageCache::default();
    let mut img_table = ImageTable::new();
    let frame = {
        let t = tree.lock().unwrap();
        paint_main(&t, &text_engine, &mut src_images, &mut img_table)
    };

    // Verify rich GUI ops are emitted (shadow, gradient, rounded border, clip, multi-size text).
    assert!(
        frame.ops.iter().any(|op| matches!(op, DrawCmd::Shadow { .. })),
        "expected shadow op in {:?}",
        frame.ops
    );
    assert!(
        frame.ops.iter().any(|op| matches!(op, DrawCmd::Gradient { .. })),
        "expected gradient rect op"
    );
    assert!(
        frame
            .ops
            .iter()
            .any(|op| matches!(op, DrawCmd::Border { radius, .. } if *radius > 0)),
        "expected rounded border op"
    );
    assert!(
        frame.ops.iter().any(|op| matches!(op, DrawCmd::ClipPush { .. })),
        "expected clip_push op from ScrollView / TextInput"
    );
    let want_small = (11.0 * DEFAULT_FONT_SCALE).round() as u32;
    let want_large = (28.0 * DEFAULT_FONT_SCALE).round() as u32;
    let has_small = frame
        .ops
        .iter()
        .any(|op| matches!(op, DrawCmd::Text { size, .. } if *size == want_small));
    let has_large = frame.ops.iter().any(|op| {
        matches!(op, DrawCmd::Text { size, text, .. } if *size == want_large && text.as_ref() == "Count: 0")
    });
    assert!(
        has_small && has_large,
        "expected scaled {want_small}px and {want_large}px text ops"
    );

    // Find the "Increment" button text op and click its pixel center!
    let (inc_x, inc_y) = find_text_xy(&frame, "Increment").expect("Increment text op");
    let bx = inc_x + 10;
    let by = inc_y + 6;

    let mut input = InputController::new();
    input.set_root(main_root(&tree.lock().unwrap()));
    {
        let mut t = tree.lock().unwrap();
        input.handle_pointer(
            &mut t,
            &control,
            PointerAction::Down,
            bx,
            by,
            1,
            WireModifiers::default(),
        );
        input.handle_pointer(
            &mut t,
            &control,
            PointerAction::Up,
            bx,
            by,
            1,
            WireModifiers::default(),
        );
    }
    settle(&tree, &control, &mut engine);

    let frame2 = {
        let t = tree.lock().unwrap();
        paint_main(&t, &text_engine, &mut src_images, &mut img_table)
    };
    assert!(
        has_text(&frame2, "Count: 1"),
        "clicking Increment should update text to Count: 1"
    );

    // Click inside TextInput and type "Hi".
    let (px, py) = find_text_xy(&frame2, "Type note").expect("TextInput placeholder");
    let ix = px + 10;
    let iy = py + 6;
    {
        let mut t = tree.lock().unwrap();
        input.handle_pointer(
            &mut t,
            &control,
            PointerAction::Down,
            ix,
            iy,
            1,
            WireModifiers::default(),
        );
        input.handle_pointer(
            &mut t,
            &control,
            PointerAction::Up,
            ix,
            iy,
            1,
            WireModifiers::default(),
        );
        input.handle_key(
            &mut t,
            &control,
            KeyAction::Down,
            "KeyH",
            Some("H"),
            WireModifiers::default(),
        );
        input.handle_key(
            &mut t,
            &control,
            KeyAction::Down,
            "KeyI",
            Some("i"),
            WireModifiers::default(),
        );
        input.handle_key(
            &mut t,
            &control,
            KeyAction::Down,
            "Backspace",
            None,
            WireModifiers::default(),
        );
        input.handle_key(
            &mut t,
            &control,
            KeyAction::Down,
            "1",
            Some("!"),
            WireModifiers::default(),
        );
        input.handle_key(
            &mut t,
            &control,
            KeyAction::Down,
            "Enter",
            None,
            WireModifiers::default(),
        );
    }
    settle(&tree, &control, &mut engine);

    let frame3 = {
        let t = tree.lock().unwrap();
        paint_main(&t, &text_engine, &mut src_images, &mut img_table)
    };
    assert!(
        has_text(&frame3, "H!"),
        "typing + Backspace into TextInput should render 'H!'"
    );
    assert!(
        has_text(&frame3, "Draft: H!"),
        "onChange should propagate 'H!' to JS signal"
    );
    assert!(
        has_text(&frame3, "Submitted: H!"),
        "pressing Enter in TextInput should fire onSubmit with 'H!'"
    );

    // Re-focus the TextInput (Enter blurred it via blur_on_submit) and
    // exercise Ctrl/Cmd + A / C / V / X / Z and Shift+ArrowLeft selection.
    let ctrl = WireModifiers(2);
    let cmd = WireModifiers(8);
    let shift = WireModifiers(1);
    {
        let mut t = tree.lock().unwrap();
        input.handle_pointer(&mut t, &control, PointerAction::Down, ix, iy, 1, WireModifiers::default());
        input.handle_pointer(&mut t, &control, PointerAction::Up, ix, iy, 1, WireModifiers::default());
        // Ctrl+A selects all ("H!"), then Cmd+C copies to clipboard.
        input.handle_key(&mut t, &control, KeyAction::Down, "a", None, ctrl);
        input.handle_key(&mut t, &control, KeyAction::Down, "c", None, cmd);
    }
    assert_eq!(
        input.take_clipboard_update().as_deref(),
        Some("H!"),
        "Ctrl+A followed by Cmd+C should publish 'H!' to desktop clipboard"
    );
    let frame_sel = {
        let t = tree.lock().unwrap();
        paint_main(&t, &text_engine, &mut src_images, &mut img_table)
    };
    assert!(
        frame_sel
            .ops
            .iter()
            .any(|op| matches!(op, DrawCmd::Rect { fill, .. } if *fill == 0x660a_84ff)),
        "selected text in focused TextInput should paint a selection highlight rect"
    );
    {
        let mut t = tree.lock().unwrap();
        // Collapse selection to right end and Cmd+V paste -> "H!H!".
        input.handle_key(&mut t, &control, KeyAction::Down, "ArrowRight", None, WireModifiers::default());
        input.handle_key(&mut t, &control, KeyAction::Down, "v", None, cmd);
    }
    settle(&tree, &control, &mut engine);
    let frame_paste = {
        let t = tree.lock().unwrap();
        paint_main(&t, &text_engine, &mut src_images, &mut img_table)
    };
    assert!(
        has_text(&frame_paste, "Draft: H!H!"),
        "Cmd+V should paste clipboard text into TextInput"
    );
    {
        let mut t = tree.lock().unwrap();
        // Shift+ArrowLeft twice selects last 2 chars ("H!"), Ctrl+X cuts them -> "H!".
        input.handle_key(&mut t, &control, KeyAction::Down, "ArrowLeft", None, shift);
        input.handle_key(&mut t, &control, KeyAction::Down, "ArrowLeft", None, shift);
        input.handle_key(&mut t, &control, KeyAction::Down, "x", None, ctrl);
    }
    assert_eq!(
        input.take_clipboard_update().as_deref(),
        Some("H!"),
        "Shift+ArrowLeft + Ctrl+X should cut the selected slice"
    );
    settle(&tree, &control, &mut engine);
    let frame_cut = {
        let t = tree.lock().unwrap();
        paint_main(&t, &text_engine, &mut src_images, &mut img_table)
    };
    assert!(
        has_text(&frame_cut, "Draft: H!"),
        "Ctrl+X should remove the selected slice from TextInput"
    );
    {
        let mut t = tree.lock().unwrap();
        // Cmd+Z undoes the cut -> restores "H!H!".
        input.handle_key(&mut t, &control, KeyAction::Down, "z", None, cmd);
    }
    settle(&tree, &control, &mut engine);
    let frame_undo = {
        let t = tree.lock().unwrap();
        paint_main(&t, &text_engine, &mut src_images, &mut img_table)
    };
    assert!(
        has_text(&frame_undo, "Draft: H!H!"),
        "Cmd+Z should undo the previous cut"
    );

    // Scroll inside ScrollView and verify content shifts upward.
    let (stx, sty) = find_text_xy(&frame3, "Scrollable content").expect("ScrollView content");
    let sx = stx + 10;
    let sy = sty + 6;
    {
        let mut t = tree.lock().unwrap();
        input.handle_wheel(&mut t, &control, sx, sy, 0, 40, WireModifiers::default());
    }
    settle(&tree, &control, &mut engine);

    let frame4 = {
        let t = tree.lock().unwrap();
        paint_main(&t, &text_engine, &mut src_images, &mut img_table)
    };
    let (_, sty_after) =
        find_text_xy(&frame4, "Scrollable content").expect("ScrollView content after scroll");
    assert!(
        sty_after < sty,
        "scrolling down by 40px should shift ScrollView content upward"
    );
}

/// Bundles an EwokOS app entry while exposing sibling `../shared/` as `./shared/`,
/// matching `nsh/runtime/src/tsx_loader.rs` on-device module resolution.
fn bundle_app_with_shared(entry: &std::path::Path) -> Result<String, nsh_bundler::BundleError> {
    use std::sync::atomic::{AtomicU64, Ordering};
    static SEQ: AtomicU64 = AtomicU64::new(0);

    let app_dir = entry.parent().expect("entry has parent dir");
    let shared_dir = app_dir.parent().map(|p| p.join("shared")).filter(|p| p.is_dir());

    let (bundle_entry, tmp_stage) = if let Some(sdir) = shared_dir {
        let stage = std::env::temp_dir().join(format!(
            "nsh_gui_pipeline_stage_{}_{}",
            std::process::id(),
            SEQ.fetch_add(1, Ordering::Relaxed)
        ));
        let _ = std::fs::remove_dir_all(&stage);
        fn copy_dir_files(src: &std::path::Path, dst: &std::path::Path) {
            std::fs::create_dir_all(dst).expect("create stage subdir");
            for ent in std::fs::read_dir(src).expect("read src dir").flatten() {
                let p = ent.path();
                let out = dst.join(ent.file_name());
                if p.is_dir() {
                    copy_dir_files(&p, &out);
                } else {
                    std::fs::copy(&p, &out).expect("copy stage file");
                }
            }
        }
        copy_dir_files(app_dir, &stage);
        copy_dir_files(&sdir, &stage.join("shared"));
        let staged_entry = stage.join(entry.file_name().expect("entry has filename"));
        (staged_entry, Some(stage))
    } else {
        (entry.to_path_buf(), None)
    };

    let res = nsh_bundler::bundle(&nsh_bundler::BundleOptions {
        entry: bundle_entry,
        minify: false,
        development: true,
        split: false,
        ui_sets: nsh_base::registry()
            .sets()
            .into_iter()
            .map(Into::into)
            .collect(),
        app: nsh_bundler::AppInfo::default(),
        asset_root_from: None,
        validate_output: true,
        extension: None,
    });
    if let Some(stage) = tmp_stage {
        let _ = std::fs::remove_dir_all(&stage);
    }
    res.map(|b| b.code)
}

#[test]
fn hello_ewokos_fits_inside_1240x1100_viewport() {
    let manifest_dir = std::path::PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    let entry = manifest_dir.join("../../apps/hello/App.tsx");
    let built = bundle_app_with_shared(&entry).expect("bundle hello-ewokos");

    let viewport = Size::new(Points(1240.0), Points(1100.0));
    let tree = Arc::new(Mutex::new(ViewTree::new(viewport)));
    let sink = TreeSink::new(tree.clone(), Arc::new(|| {}));
    let text_engine = EwokTextEngine::new(None);

    let mut cfg = EngineConfig::new(App::Js(Bundle::source(built)));
    cfg.viewport = viewport;
    cfg.environment = ewokos_environment(1240, 1100, ColorScheme::Dark);
    cfg.header_heights = NO_NATIVE_HEADER;
    cfg.ui_sets = vec![nsh_base::registry()];
    cfg.cache = CacheOptions::off();

    let mut engine =
        LocalEngine::start(cfg, text_engine.clone(), sink).expect("start LocalEngine");
    let control = engine.control();
    {
        tree.lock().unwrap().sync_root_sizes(&control);
    }
    settle(&tree, &control, &mut engine);
    {
        tree.lock().unwrap().sync_root_sizes(&control);
    }
    settle(&tree, &control, &mut engine);

    let mut src_images = SourceImageCache::default();
    let mut img_table = ImageTable::new();
    let frame = {
        let t = tree.lock().unwrap();
        paint_main(&t, &text_engine, &mut src_images, &mut img_table)
    };

    let (max_right, max_bottom) = max_rect_extents(&frame);

    let summary = {
        let t = tree.lock().unwrap();
        let mut lines = Vec::new();
        fn dump(t: &ViewTree, id: nsh_core::NodeId, depth: usize, out: &mut Vec<String>) {
            if depth > 4 { return; }
            if let Some(n) = t.nodes.get(&id) {
                out.push(format!(
                    "{}id={:?} kind={:?} frame=({:.0},{:.0} {:.0}x{:.0}) children={}",
                    "  ".repeat(depth),
                    id,
                    n.kind,
                    n.frame.origin.x.0,
                    n.frame.origin.y.0,
                    n.frame.size.width.0,
                    n.frame.size.height.0,
                    n.children.len(),
                ));
                for &c in &n.children {
                    dump(t, c, depth + 1, out);
                }
            }
        }
        dump(&t, nsh_core::ROOT_ID, 0, &mut lines);
        lines.join("\n")
    };
    assert!(
        max_right <= 1240,
        "hello-ewokos rect overflowed 1240px width: max_right={max_right}\n{summary}"
    );
    assert!(
        max_bottom <= 1100,
        "hello-ewokos rect overflowed 1100px height: max_bottom={max_bottom}"
    );

    // Simulate maximizing to 1258x1491 and verify layout expands to fill the full height!
    let max_size = Size::new(Points(1258.0), Points(1491.0));
    {
        let mut t = tree.lock().unwrap();
        t.set_viewport(max_size);
        t.sync_root_sizes(&control);
    }
    control.resize(max_size);
    control.set_environment(ewokos_environment(1258, 1491, ColorScheme::Dark));
    settle(&tree, &control, &mut engine);

    let max_frame = {
        let t = tree.lock().unwrap();
        paint_main(&t, &text_engine, &mut src_images, &mut img_table)
    };
    let (_, max_h_expanded) = max_rect_extents(&max_frame);
    assert_eq!(
        max_h_expanded, 1491,
        "maximized hello-ewokos should fill full 1491px height"
    );

    // Simulate restoring back to 1240x1100 and verify layout shrinks cleanly!
    {
        let mut t = tree.lock().unwrap();
        t.set_viewport(viewport);
        t.sync_root_sizes(&control);
    }
    control.resize(viewport);
    control.set_environment(ewokos_environment(1240, 1100, ColorScheme::Dark));
    settle(&tree, &control, &mut engine);

    let restored_frame = {
        let t = tree.lock().unwrap();
        paint_main(&t, &text_engine, &mut src_images, &mut img_table)
    };
    let (_, restored_h) = max_rect_extents(&restored_frame);
    assert_eq!(
        restored_h, 1100,
        "restored hello-ewokos should shrink back to 1100px height"
    );
}

#[test]
fn finder_lists_navigates_and_previews_via_host_channel() {
    use nsh_engine::HostChannel;
    use serde_json::json;

    let manifest_dir = std::path::PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    let entry = manifest_dir.join("../../apps/finder/App.tsx");
    let built = bundle_app_with_shared(&entry).expect("bundle finder");

    let host_channel = HostChannel::new();
    host_channel.handle("ewok.fs.list", |call| {
        let path = call
            .data()
            .get("path")
            .and_then(|v| v.as_str())
            .unwrap_or("/");
        let res = match path {
            "/" => json!({
                "ok": true,
                "path": "/",
                "entries": [
                    { "name": "bin", "kind": "dir", "size": 0, "mode": 0o755 },
                    { "name": "drivers", "kind": "dir", "size": 0, "mode": 0o755 },
                    { "name": "etc", "kind": "dir", "size": 0, "mode": 0o755 },
                    { "name": "usr", "kind": "dir", "size": 0, "mode": 0o755 }
                ]
            }),
            "/etc" => json!({
                "ok": true,
                "path": "/etc",
                "entries": [
                    { "name": "desk", "kind": "dir", "size": 0, "mode": 0o755 },
                    { "name": "init0.rd", "kind": "file", "size": 42, "mode": 0o644 }
                ]
            }),
            other => json!({
                "ok": true,
                "path": other,
                "entries": []
            }),
        };
        call.resolve(res);
    });
    host_channel.handle("ewok.fs.read", |call| {
        let path = call
            .data()
            .get("path")
            .and_then(|v| v.as_str())
            .unwrap_or("")
            .to_owned();
        call.resolve(json!({
            "ok": true,
            "path": path,
            "size": 42,
            "mode": 0o644,
            "binary": false,
            "truncated": false,
            "text": "@/bin/ipcserv /drivers/deskd /dev/desk"
        }));
    });

    let viewport = Size::new(Points(1240.0), Points(1100.0));
    let tree = Arc::new(Mutex::new(ViewTree::new(viewport)));
    let sink = TreeSink::new(tree.clone(), Arc::new(|| {}));
    let text_engine = EwokTextEngine::new(None);

    let mut caps = nsh_core::access::Capabilities::all();
    caps.host = vec!["ewok.fs.*".into()];
    let policy = nsh_engine::Policy {
        harden: false,
        declared: Some(caps),
        granted: None,
    };

    let mut cfg = EngineConfig::new(App::Js(Bundle::source(built).with_policy(policy)));
    cfg.viewport = viewport;
    cfg.environment = ewokos_environment(1240, 1100, ColorScheme::Dark);
    cfg.header_heights = NO_NATIVE_HEADER;
    cfg.ui_sets = vec![nsh_base::registry()];
    cfg.cache = CacheOptions::off();
    cfg.host = host_channel;

    let mut engine =
        LocalEngine::start(cfg, text_engine.clone(), sink).expect("start LocalEngine");
    let control = engine.control();
    for _ in 0..4 {
        tree.lock().unwrap().sync_root_sizes(&control);
        settle(&tree, &control, &mut engine);
    }

    let mut src_images = SourceImageCache::default();
    let mut img_table = ImageTable::new();
    let frame = {
        let t = tree.lock().unwrap();
        paint_main(&t, &text_engine, &mut src_images, &mut img_table)
    };

    let (max_right, max_bottom) = max_rect_extents(&frame);
    assert!(max_right <= 1240, "finder overflowed width: {max_right}");
    assert!(max_bottom <= 1100, "finder overflowed height: {max_bottom}");
    let texts = all_texts(&frame);
    assert!(
        texts.contains(&"drivers"),
        "expected root directory entry 'drivers' in Finder list; got texts: {texts:?}"
    );

    // Click "System" in the left sidebar to navigate to /etc.
    let (sys_x, sys_y) = find_text_xy(&frame, "System").expect("System sidebar item");
    let sx = sys_x + 12;
    let sy = sys_y + 8;

    let mut input = InputController::new();
    input.set_root(main_root(&tree.lock().unwrap()));
    {
        let mut t = tree.lock().unwrap();
        input.handle_pointer(&mut t, &control, PointerAction::Down, sx, sy, 1, WireModifiers::default());
        input.handle_pointer(&mut t, &control, PointerAction::Up, sx, sy, 1, WireModifiers::default());
    }
    for _ in 0..4 {
        settle(&tree, &control, &mut engine);
    }

    let etc_frame = {
        let t = tree.lock().unwrap();
        paint_main(&t, &text_engine, &mut src_images, &mut img_table)
    };
    let (init_x, init_y) = find_text_xy(&etc_frame, "init0.rd").expect("init0.rd entry in /etc");
    let ix = init_x + 10;
    let iy = init_y + 8;

    // Click init0.rd to trigger Quick Look preview via ewok.fs.read.
    {
        let mut t = tree.lock().unwrap();
        input.handle_pointer(&mut t, &control, PointerAction::Down, ix, iy, 1, WireModifiers::default());
        input.handle_pointer(&mut t, &control, PointerAction::Up, ix, iy, 1, WireModifiers::default());
    }
    for _ in 0..4 {
        settle(&tree, &control, &mut engine);
    }

    let preview_frame = {
        let t = tree.lock().unwrap();
        paint_main(&t, &text_engine, &mut src_images, &mut img_table)
    };
    let preview_texts = all_texts(&preview_frame);
    let preview_joined = preview_texts.join("");
    assert!(
        preview_joined.contains("/drivers/deskd"),
        "expected Quick Look preview text from ewok.fs.read; got: {preview_texts:?}"
    );

    // Single-click folder "desk": selects it with NO inline "Open" button.
    let (desk_x, desk_y) = find_text_xy(&preview_frame, "desk").expect("desk folder row in /etc");
    let dx = desk_x + 10;
    let dy = desk_y + 8;
    {
        let mut t = tree.lock().unwrap();
        input.handle_pointer(&mut t, &control, PointerAction::Down, dx, dy, 1, WireModifiers::default());
        input.handle_pointer(&mut t, &control, PointerAction::Up, dx, dy, 1, WireModifiers::default());
    }
    for _ in 0..4 {
        settle(&tree, &control, &mut engine);
    }
    let sel_dir_frame = {
        let t = tree.lock().unwrap();
        paint_main(&t, &text_engine, &mut src_images, &mut img_table)
    };
    assert!(
        !has_text(&sel_dir_frame, "Open"),
        "selected folder row should not show an inline 'Open' button"
    );

    // Focus the search filter input, type "init", and press Enter.
    let (flt_x, flt_y) =
        find_text_xy(&sel_dir_frame, "Filter folder...").expect("Filter folder... placeholder");
    let fx = flt_x + 10;
    let fy = flt_y + 8;
    {
        let mut t = tree.lock().unwrap();
        input.handle_pointer(&mut t, &control, PointerAction::Down, fx, fy, 1, WireModifiers::default());
        input.handle_pointer(&mut t, &control, PointerAction::Up, fx, fy, 1, WireModifiers::default());
        for (code, ch) in [("i", "i"), ("n", "n"), ("i", "i"), ("t", "t")] {
            input.handle_key(&mut t, &control, KeyAction::Down, code, Some(ch), WireModifiers::default());
        }
        input.handle_key(&mut t, &control, KeyAction::Down, "Enter", None, WireModifiers::default());
    }
    for _ in 0..4 {
        settle(&tree, &control, &mut engine);
    }
    let filtered_frame = {
        let t = tree.lock().unwrap();
        paint_main(&t, &text_engine, &mut src_images, &mut img_table)
    };
    let filtered_texts = all_texts(&filtered_frame);
    assert!(
        filtered_texts.contains(&"init0.rd") && !filtered_texts.contains(&"desk"),
        "search filter 'init' should show init0.rd and hide desk; got: {filtered_texts:?}"
    );
}

#[test]
fn shell_menu_hover_switches_and_about_window_is_centered_with_ewokos_title() {
    use nsh_core::desktop::{DesktopCommand, WindowPosition};

    let manifest_dir = std::path::PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    let entry = manifest_dir.join("../../apps/desktop/App.tsx");
    let built = bundle_app_with_shared(&entry).expect("bundle apps/desktop/App.tsx");

    let viewport = Size::new(Points(1280.0), Points(800.0));
    let tree = Arc::new(Mutex::new(ViewTree::new(viewport)));
    let sink = TreeSink::new(tree.clone(), Arc::new(|| {}));
    let text_engine = EwokTextEngine::new(None);

    let host = nsh_engine::HostChannel::new();
    host.handle("ewok.wm.subscribe", |call| {
        call.resolve(serde_json::json!({ "windows": [] }));
    });
    host.handle("ewok.fs.read", |call| {
        call.resolve(serde_json::json!({ "ok": false, "path": "/etc/desk/shell.json" }));
    });
    host.handle("ewok.window.background", |call| {
        call.resolve(serde_json::Value::Null);
    });

    let mut caps = nsh_core::access::Capabilities::all();
    caps.host = vec!["ewok.*".into()];
    let policy = nsh_engine::Policy {
        harden: false,
        declared: Some(caps),
        granted: None,
    };

    let mut cfg = EngineConfig::new(App::Js(Bundle::source(built).with_policy(policy)));
    cfg.viewport = viewport;
    cfg.environment = ewokos_environment(1280, 800, ColorScheme::Dark);
    cfg.header_heights = NO_NATIVE_HEADER;
    cfg.ui_sets = vec![nsh_base::registry()];
    cfg.cache = CacheOptions::off();
    cfg.host = host.clone();

    let mut engine = LocalEngine::start(cfg, text_engine.clone(), sink).expect("start shell");
    let control = engine.control();
    settle(&tree, &control, &mut engine);

    // Connect display so MenuBar + Dock + Desktop mount.
    let _ = host.send(
        "ewok.connected",
        serde_json::json!({
            "display": {
                "width": 1280,
                "height": 800,
                "shape": "rect",
                "radius": 0,
                "safe": { "x": 0, "y": 0, "width": 1280, "height": 800 }
            }
        }),
    );
    for _ in 0..8 {
        settle(&tree, &control, &mut engine);
    }

    // Locate the MenuBar window root from opened DesktopCommands.
    let mount_cmds: Vec<_> = {
        let mut t = tree.lock().unwrap();
        std::mem::take(&mut t.window_commands)
    };
    let menubar_root = mount_cmds
        .iter()
        .find_map(|(root, cmd)| match cmd {
            DesktopCommand::OpenWindow(open) if open.options.id == "menubar" => Some(*root),
            _ => None,
        })
        .expect("menubar window should open after display connects");

    // Size menubar to 1280x40 and paint it to locate "File", "Edit", and Apple menu.
    control.set_root_size(menubar_root, Size::new(Points(1280.0), Points(40.0)), EdgeInsets::default());
    let _ = engine.pump();
    let mut src_images = SourceImageCache::default();
    let mut img_table = ImageTable::new();
    let bar_frame = {
        let t = tree.lock().unwrap();
        paint_root(&t, menubar_root, (1280.0, 40.0), true, &text_engine, None, &mut src_images, &mut img_table)
    };
    let find_text = |label: &str| {
        find_text_xy(&bar_frame, label)
            .map(|(x, y)| (x + 6, y + 6))
            .unwrap_or_else(|| panic!("menu title '{label}' not found in menubar ops"))
    };
    let (fx, _) = find_text("File");
    let (ex, ey) = find_text("Edit");
    let (ax, ay) = bar_frame
        .ops
        .iter()
        .find_map(|op| match op {
            DrawCmd::Image { x, y, .. } => Some((*x + 6, *y + 6)),
            _ => None,
        })
        .expect("apple menu glyph not found in menubar");

    let mut input = InputController::new();
    input.set_root(menubar_root);

    // 1. Pressing at the very top edge above "File" opens menu-file immediately.
    {
        let mut t = tree.lock().unwrap();
        input.handle_pointer(&mut t, &control, PointerAction::Down, fx, 0, 1, WireModifiers::default());
    }
    let _ = engine.pump();
    let open_file_cmds: Vec<_> = {
        let mut t = tree.lock().unwrap();
        std::mem::take(&mut t.window_commands)
    };
    assert!(
        open_file_cmds.iter().any(|(_, cmd)| matches!(cmd, DesktopCommand::OpenWindow(o) if o.options.id == "menu-file")),
        "pressing 'File' at y=0 should open menu-file"
    );

    // 2. Hovering over "Edit" (Move without click) must switch immediately to menu-edit.
    {
        let mut t = tree.lock().unwrap();
        input.handle_pointer(&mut t, &control, PointerAction::Move, ex, ey, 0, WireModifiers::default());
    }
    let _ = engine.pump();
    let switch_cmds: Vec<_> = {
        let mut t = tree.lock().unwrap();
        std::mem::take(&mut t.window_commands)
    };
    assert!(
        switch_cmds.iter().any(|(_, cmd)| matches!(cmd, DesktopCommand::OpenWindow(o) if o.options.id == "menu-edit")),
        "hovering 'Edit' while 'File' is open must switch to menu-edit without clicking"
    );

    // 3. Hovering over the Apple menu switches to menu-apple; clicking "About EwokOS" opens About centered & titled "EwokOS".
    {
        let mut t = tree.lock().unwrap();
        input.handle_pointer(&mut t, &control, PointerAction::Move, ax, ay, 0, WireModifiers::default());
    }
    let _ = engine.pump();
    let apple_cmds: Vec<_> = {
        let mut t = tree.lock().unwrap();
        std::mem::take(&mut t.window_commands)
    };
    let apple_root = apple_cmds
        .iter()
        .find_map(|(root, cmd)| match cmd {
            DesktopCommand::OpenWindow(o) if o.options.id == "menu-system" => Some(*root),
            _ => None,
        })
        .expect("hovering system menu should open menu-system");
    control.set_root_size(apple_root, Size::new(Points(280.0), Points(160.0)), EdgeInsets::default());
    let _ = engine.pump();
    let apple_frame = {
        let t = tree.lock().unwrap();
        paint_root(&t, apple_root, (280.0, 160.0), true, &text_engine, None, &mut src_images, &mut img_table)
    };
    let (about_x, about_y) =
        find_text_xy(&apple_frame, "About EwokOS").expect("About EwokOS item in Apple menu");
    let bx = about_x + 6;
    let by = about_y + 6;
    input.set_root(apple_root);
    {
        let mut t = tree.lock().unwrap();
        input.handle_pointer(&mut t, &control, PointerAction::Down, bx, by, 1, WireModifiers::default());
        input.handle_pointer(&mut t, &control, PointerAction::Up, bx, by, 1, WireModifiers::default());
    }
    let _ = engine.pump();
    let about_cmds: Vec<_> = {
        let mut t = tree.lock().unwrap();
        std::mem::take(&mut t.window_commands)
    };
    let (about_root, about_open) = about_cmds
        .iter()
        .find_map(|(root, cmd)| match cmd {
            DesktopCommand::OpenWindow(o) if o.options.id == "about" => Some((*root, o)),
            _ => None,
        })
        .expect("clicking 'About EwokOS' should open the 'about' dialog");
    assert_eq!(
        about_open.options.attributes.title.as_deref(),
        Some("About EwokOS"),
        "About dialog title must be 'About EwokOS'"
    );
    assert!(
        matches!(about_open.options.default_position, Some(WindowPosition::Center)),
        "About dialog must request defaultPosition='center'"
    );
    let about_size = about_open.options.default_size.expect("about defaultSize");
    let (aw, ah) = (about_size.width.0, about_size.height.0);
    control.set_root_size(about_root, about_size, EdgeInsets::default());
    let _ = engine.pump();
    let about_frame = {
        let t = tree.lock().unwrap();
        paint_root(&t, about_root, (aw, ah), false, &text_engine, None, &mut src_images, &mut img_table)
    };
    let footer_y = about_frame
        .ops
        .iter()
        .filter_map(|op| match op {
            DrawCmd::Text { y, .. } => Some(*y as i64),
            _ => None,
        })
        .max()
        .expect("About dialog should render footer text");
    assert!(
        footer_y + 14 <= (ah as i64) - 10,
        "About dialog footer must fit with bottom whitespace (>=10px); footer_y={footer_y}, height={ah}"
    );

    // 4. Verify Surface::spec propagates minimizable=false / maximizable=false for About.
    let about_surface = nsh_platform_ewokos::windows::Surface::open(
        1,
        about_root,
        about_open,
        Some((1280, 800)),
        (500, 516),
    );
    let about_spec = about_surface.spec();
    assert_eq!(about_spec["minimizable"], serde_json::json!(false));
    assert_eq!(about_spec["maximizable"], serde_json::json!(false));
    assert_eq!(about_spec["resizable"], serde_json::json!(false));
    assert_eq!(about_spec["taskbar"], serde_json::json!(false));

    // 5. Clicking Apple -> About EwokOS while About is already open must Focus it (not no-op).
    input.set_root(menubar_root);
    {
        let mut t = tree.lock().unwrap();
        input.handle_pointer(&mut t, &control, PointerAction::Down, ax, ay, 1, WireModifiers::default());
        input.handle_pointer(&mut t, &control, PointerAction::Up, ax, ay, 1, WireModifiers::default());
    }
    let _ = engine.pump();
    let apple_cmds2: Vec<_> = {
        let mut t = tree.lock().unwrap();
        std::mem::take(&mut t.window_commands)
    };
    let apple_root2 = apple_cmds2
        .iter()
        .find_map(|(root, cmd)| match cmd {
            DesktopCommand::OpenWindow(o) if o.options.id == "menu-system" => Some(*root),
            _ => None,
        })
        .expect("second click on system menu should open menu-system");
    control.set_root_size(apple_root2, Size::new(Points(260.0), Points(200.0)), EdgeInsets::default());
    let _ = engine.pump();
    let apple_frame2 = {
        let t = tree.lock().unwrap();
        paint_root(&t, apple_root2, (260.0, 200.0), true, &text_engine, None, &mut src_images, &mut img_table)
    };
    let (about_x2, about_y2) = find_text_xy(&apple_frame2, "About EwokOS")
        .expect("Apple menu should contain 'About EwokOS' item");
    let bx2 = about_x2 + 6;
    let by2 = about_y2 + 6;
    input.set_root(apple_root2);
    {
        let mut t = tree.lock().unwrap();
        input.handle_pointer(&mut t, &control, PointerAction::Down, bx2, by2, 1, WireModifiers::default());
        input.handle_pointer(&mut t, &control, PointerAction::Up, bx2, by2, 1, WireModifiers::default());
    }
    let _ = engine.pump();
    let focus_cmds: Vec<_> = {
        let mut t = tree.lock().unwrap();
        std::mem::take(&mut t.window_commands)
    };
    assert!(
        focus_cmds.iter().any(|(root, cmd)| {
            *root == about_root
                && matches!(cmd, DesktopCommand::Request(nsh_core::desktop::WindowRequest::Focus))
        }),
        "selecting 'About EwokOS' while already open must emit WindowRequest::Focus on About; got: {focus_cmds:?}"
    );

    // 6. Minimizing a window must widen & recenter the Dock via SetBounds, and clearing
    // the window list (last window closed) must shrink the Dock back to baseline width.
    let dock_open = mount_cmds
        .iter()
        .find_map(|(root, cmd)| match cmd {
            DesktopCommand::OpenWindow(o) if o.options.id == "dock" => Some((*root, o.clone())),
            _ => None,
        })
        .expect("dock window should open after display connects");
    let (dock_root, dock_open) = dock_open;
    let base_w = dock_open.options.default_size.expect("dock defaultSize").width.0;

    let _ = host.send(
        "ewok.wm.windows",
        serde_json::json!({
            "windows": [{
                "id": 7,
                "title": "Finder",
                "app": "finder",
                "state": "minimized",
                "focused": false,
                "mapped": false
            }]
        }),
    );
    let _ = engine.pump();
    let min_cmds: Vec<_> = {
        let mut t = tree.lock().unwrap();
        std::mem::take(&mut t.window_commands)
    };
    let widened = min_cmds
        .iter()
        .find_map(|(root, cmd)| match cmd {
            DesktopCommand::Request(nsh_core::desktop::WindowRequest::SetBounds(frame))
                if *root == dock_root =>
            {
                frame.width.map(|w| w.0)
            }
            _ => None,
        })
        .expect("minimizing a window should resize the Dock via SetBounds");
    assert!(
        widened > base_w,
        "Dock width should grow for minimized window tile: base={base_w}, widened={widened}"
    );

    let _ = host.send("ewok.wm.windows", serde_json::json!({ "windows": [] }));
    let _ = engine.pump();
    let empty_cmds: Vec<_> = {
        let mut t = tree.lock().unwrap();
        std::mem::take(&mut t.window_commands)
    };
    let shrunk = empty_cmds
        .iter()
        .find_map(|(root, cmd)| match cmd {
            DesktopCommand::Request(nsh_core::desktop::WindowRequest::SetBounds(frame))
                if *root == dock_root =>
            {
                frame.width.map(|w| w.0)
            }
            _ => None,
        })
        .expect("closing the last window should shrink the Dock back via SetBounds");
    assert_eq!(
        shrunk, base_w,
        "Dock width should return to baseline after last window closes"
    );
}

#[test]
fn subsurface_media_and_3d_apps_mount_and_paint() {
    let repo_root = std::path::Path::new(env!("CARGO_MANIFEST_DIR"))
        .parent()
        .unwrap()
        .parent()
        .unwrap();
    let cases = [
        ("apps/music/App.tsx", 980.0_f32, 680.0_f32),
        ("apps/video/App.tsx", 1060.0_f32, 700.0_f32),
        ("apps/studio3d/App.tsx", 1080.0_f32, 720.0_f32),
        ("apps/settings/App.tsx", 860.0_f32, 580.0_f32),
    ];
    for (rel_path, w, h) in cases {
        let src_path = repo_root.join(rel_path);
        let built = bundle_app_with_shared(&src_path)
            .unwrap_or_else(|e| panic!("{rel_path}: bundle failed: {e:?}"));

        let viewport = Size::new(Points(w), Points(h));
        let tree = Arc::new(Mutex::new(ViewTree::new(viewport)));
        let sink = TreeSink::new(tree.clone(), Arc::new(|| {}));
        let text_engine = EwokTextEngine::new(None);

        let mut cfg = EngineConfig::new(App::Js(Bundle::source(built)));
        cfg.viewport = viewport;
        cfg.environment = ewokos_environment(w as u32, h as u32, ColorScheme::Dark);
        cfg.header_heights = NO_NATIVE_HEADER;
        cfg.ui_sets = vec![nsh_base::registry()];
        cfg.cache = CacheOptions::off();

        let mut engine = LocalEngine::start(cfg, text_engine.clone(), sink)
            .unwrap_or_else(|| panic!("{rel_path}: LocalEngine::start returned None"));
        let control = engine.control();
        settle(&tree, &control, &mut engine);

        let mut src_images = SourceImageCache::default();
        let mut img_table = ImageTable::new();
        let frame = {
            let t = tree.lock().unwrap();
            paint_main(&t, &text_engine, &mut src_images, &mut img_table)
        };
        assert!(
            frame.ops.len() > 20,
            "{rel_path}: expected rich painted UI (>20 ops), got {}",
            frame.ops.len()
        );
    }
}

/// The app's main window: its first `<Window>` (the implicit one of an app
/// that mounts none), the root without windows.
fn main_root(t: &ViewTree) -> NodeId {
    t.window_roots.iter().copied().min().unwrap_or(ROOT_ID)
}

/// Pumps the engine and sizes every window it opened to the viewport, as the
/// host does with `set_root_size` for the surface the window shows on.
fn settle(tree: &Arc<Mutex<ViewTree>>, control: &EngineControl, engine: &mut LocalEngine<EwokTextEngine>) {
    for _ in 0..2 {
        let _ = engine.pump();
        let mut t = tree.lock().unwrap();
        t.sync_root_sizes(control);
        for &root in &t.window_roots {
            control.set_root_size(root, t.viewport, EdgeInsets::default());
        }
    }
    let _ = engine.pump();
}

/// Paints the main window at its laid-out size.
fn paint_main(
    t: &ViewTree,
    text_engine: &EwokTextEngine,
    source_images: &mut SourceImageCache,
    images: &mut ImageTable,
) -> PaintedFrame {
    let root = main_root(t);
    let size = t.viewport;
    paint_root(t, root, (size.width.0, size.height.0), false, text_engine, None, source_images, images)
}
