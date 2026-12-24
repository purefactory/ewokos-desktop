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
    let (init_x, init_y) = find_text_xy(&etc_frame, "init0.rd")
        .unwrap_or_else(|| panic!("init0.rd entry in /etc; got texts={:?}", all_texts(&etc_frame)));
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

#[test]
fn environment_idiom_and_insets_v13() {
    use nsh_core::platform::{Idiom, Lifecycle};
    use nsh_platform_ewokos::{EwokEnvironmentOptions, ewokos_environment_full, infer_idiom};

    // Phone portrait 1260x2736 @ 3x -> 420x912 pt -> Idiom::Phone
    assert_eq!(infer_idiom(1260, 2736, 3.0), Idiom::Phone);
    // Phone landscape 2736x1260 @ 3x -> 912x420 pt -> Idiom::Phone
    assert_eq!(infer_idiom(2736, 1260, 3.0), Idiom::Phone);
    // Desktop 2752x2064 @ 2x -> 1376x1032 pt -> Idiom::Desktop
    assert_eq!(infer_idiom(2752, 2064, 2.0), Idiom::Desktop);
    // Desktop 1280x720 @ 1x -> Idiom::Desktop
    assert_eq!(infer_idiom(1280, 720, 1.0), Idiom::Desktop);

    let env = ewokos_environment_full(&EwokEnvironmentOptions {
        width: 1260,
        height: 2736,
        color_scheme: ColorScheme::Light,
        accent_argb: 0xFF0A84FF,
        ui_scale: 3.0,
        idiom: None,
        safe_area_px: [144, 0, 102, 0],
        keyboard_height_px: 720,
        keyboard_duration_ms: 250,
        lifecycle: Lifecycle::Background,
    });
    assert_eq!(env.idiom, Idiom::Phone);
    assert_eq!(env.safe_area.top.0, 144.0);
    assert_eq!(env.safe_area.bottom.0, 102.0);
    assert_eq!(env.keyboard_height.0, 720.0);
    assert_eq!(env.keyboard_duration, 250.0);
    assert_eq!(env.lifecycle, Lifecycle::Background);
    assert!(env.accent_color.is_some());
}

#[test]
fn touch_tap_and_cancel_pipeline() {
    use nsh_platform_ewokos::TouchAction;

    let src = r##"
import { mount, Scroll, signal, Text, View } from "nsh";
function App() {
  const count = signal(0);
  return (
    <View style={{ width: "100%", height: "100%", padding: 16, gap: 12 }}>
      <View
        style={{ width: 160, height: 60, backgroundColor: "#2563eb" }}
        onPress={() => count.set(count() + 1)}
      >
        <Text>{() => `Taps:${count()}`}</Text>
      </View>
      <Scroll style={{ width: 320, height: 120 }}>
        <View style={{ height: 480, padding: 8 }}>
          <Text>ScrollContent</Text>
        </View>
      </Scroll>
    </View>
  );
}
mount(App);
"##;
    let built = nsh_bundler::compile_module("touch_test.tsx", src, &[]).expect("compile tsx");
    let viewport = Size {
        width: Points(400.0),
        height: Points(300.0),
    };
    let tree = Arc::new(Mutex::new(ViewTree::new(viewport)));
    let wake: Arc<dyn Fn() + Send + Sync> = Arc::new(|| {});
    let sink = TreeSink::new(tree.clone(), wake);
    let text_engine = EwokTextEngine::new(None);
    let mut cfg = EngineConfig::new(App::Js(Bundle::source(built)));
    cfg.viewport = viewport;
    cfg.environment = ewokos_environment(400, 300, ColorScheme::Dark);
    cfg.header_heights = NO_NATIVE_HEADER;
    cfg.ui_sets = vec![nsh_base::registry()];
    cfg.cache = CacheOptions::off();

    let mut engine = LocalEngine::start(cfg, text_engine.clone(), sink).expect("start");
    let control = engine.control();
    settle(&tree, &control, &mut engine);

    let mut input = InputController::new();
    input.set_root(main_root(&tree.lock().unwrap()));

    // Tap inside button (x=60, y=40): should increment count to 1.
    {
        let mut t = tree.lock().unwrap();
        input.handle_touch(&mut t, &control, TouchAction::Down, 1, 60, 40, 1.0);
        input.handle_touch(&mut t, &control, TouchAction::Up, 1, 60, 40, 0.0);
    }
    settle(&tree, &control, &mut engine);

    let mut src_images = SourceImageCache::default();
    let mut img_table = ImageTable::new();
    let frame = paint_main(&tree.lock().unwrap(), &text_engine, &mut src_images, &mut img_table);
    assert!(all_texts(&frame).contains(&"Taps:1"), "expected Taps:1, got {:?}", all_texts(&frame));

    // Cancelled touch (system gesture grab): must NOT increment count.
    {
        let mut t = tree.lock().unwrap();
        input.handle_touch(&mut t, &control, TouchAction::Down, 2, 60, 40, 1.0);
        input.handle_touch(&mut t, &control, TouchAction::Cancel, 2, 60, 40, 0.0);
    }
    settle(&tree, &control, &mut engine);

    let frame2 = paint_main(&tree.lock().unwrap(), &text_engine, &mut src_images, &mut img_table);
    assert!(all_texts(&frame2).contains(&"Taps:1"), "cancel must not fire press; got {:?}", all_texts(&frame2));

    // Finger drag up inside Scroll (y=180 -> y=120): should scroll down by > 0.
    {
        let mut t = tree.lock().unwrap();
        input.handle_touch(&mut t, &control, TouchAction::Down, 3, 100, 180, 1.0);
        input.handle_touch(&mut t, &control, TouchAction::Move, 3, 100, 150, 1.0);
        input.handle_touch(&mut t, &control, TouchAction::Move, 3, 100, 120, 1.0);
        input.handle_touch(&mut t, &control, TouchAction::Up, 3, 100, 120, 0.0);
    }
    settle(&tree, &control, &mut engine);
    let scrolled = tree
        .lock()
        .unwrap()
        .nodes
        .values()
        .any(|n| n.kind == nsh_core::ViewKind::Scroll && n.scroll.offset.y.0 > 20.0);
    assert!(scrolled, "expected touch drag to scroll the Scroll container");
}

#[test]
fn desktop_mobile_shell_mounts_and_renders_home_status_and_gesture_bar() {
    let manifest_dir = std::path::PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    let entry = manifest_dir.join("../../apps/desktop-mobile/App.tsx");
    let built = bundle_app_with_shared(&entry).expect("bundle apps/desktop-mobile/App.tsx");

    let viewport = Size::new(Points(420.0), Points(912.0));
    let tree = Arc::new(Mutex::new(ViewTree::new(viewport)));
    let sink = TreeSink::new(tree.clone(), Arc::new(|| {}));
    let text_engine = EwokTextEngine::new(None);

    let host = nsh_engine::HostChannel::new();
    let wm_policy_called = Arc::new(std::sync::atomic::AtomicBool::new(false));
    let wm_policy_flag = wm_policy_called.clone();
    host.handle("ewok.wm.setPolicy", move |call| {
        if call.data().get("mode").and_then(|v| v.as_str()) == Some("mobile") {
            wm_policy_flag.store(true, std::sync::atomic::Ordering::SeqCst);
        }
        call.resolve(serde_json::json!({ "ok": true }));
    });
    host.handle("ewok.display.info", |call| {
        call.resolve(serde_json::json!({
            "width": 420, "height": 912, "scale": 3.0, "rotation": 0,
            "shape": "rect", "radius": 0,
            "safe": { "x": 0, "y": 0, "width": 420, "height": 912 }
        }));
    });
    let bottom_inset_zero = Arc::new(std::sync::atomic::AtomicBool::new(false));
    let bottom_inset_flag = bottom_inset_zero.clone();
    host.handle("ewok.display.setInsets", move |call| {
        if call.data().get("bottom").and_then(|v| v.as_i64()) == Some(0) {
            bottom_inset_flag.store(true, std::sync::atomic::Ordering::SeqCst);
        }
        call.resolve(serde_json::json!({ "ok": true }));
    });
    host.handle("ewok.gesture.grab", |call| {
        call.resolve(serde_json::json!({ "ok": true, "grabId": 1 }));
    });
    host.handle("ewok.wm.subscribe", |call| {
        call.resolve(serde_json::json!({ "windows": [] }));
    });
    host.handle("ewok.apps.list", |call| {
        call.resolve(serde_json::json!({
            "ok": true,
            "apps": [
                { "id": "com.ewokos.finder", "shortId": "finder", "name": "Finder", "role": "app", "path": "/apps/finder", "icon": "finder", "category": "utilities", "formFactors": ["mobile"], "orientation": "any", "launchMode": "singleInstance", "dockOrder": 10, "pinned": true, "accent": "#2563eb", "native": false },
                { "id": "com.ewokos.music", "shortId": "music", "name": "Music", "role": "app", "path": "/apps/music", "icon": "music", "category": "media", "formFactors": ["mobile"], "orientation": "any", "launchMode": "singleInstance", "dockOrder": 20, "pinned": true, "accent": "#f43f5e", "native": false },
                { "id": "com.ewokos.studio3d", "shortId": "studio3d", "name": "Studio 3D", "role": "app", "path": "/apps/studio3d", "icon": "studio3d", "category": "graphics", "formFactors": ["mobile"], "orientation": "any", "launchMode": "singleInstance", "dockOrder": 50, "pinned": false, "accent": "#06b6d4", "native": false }
            ]
        }));
    });
    host.handle("ewok.fs.read", |call| {
        call.resolve(serde_json::json!({ "ok": false }));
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
    cfg.environment = ewokos_environment(420, 912, ColorScheme::Dark);
    cfg.header_heights = NO_NATIVE_HEADER;
    cfg.ui_sets = vec![nsh_base::registry()];
    cfg.cache = CacheOptions::off();
    cfg.host = host;

    let mut engine = LocalEngine::start(cfg, text_engine.clone(), sink).expect("start desktop-mobile");
    let control = engine.control();
    for _ in 0..4 {
        settle(&tree, &control, &mut engine);
    }

    assert!(
        wm_policy_called.load(std::sync::atomic::Ordering::SeqCst),
        "desktop-mobile must configure DESK_WM_POLICY_MOBILE via ewok.wm.setPolicy"
    );
    assert!(
        bottom_inset_zero.load(std::sync::atomic::Ordering::SeqCst),
        "desktop-mobile must set bottom inset to 0 so apps render full-bleed without colliding with host home bars"
    );

    let mut src_images = SourceImageCache::default();
    let mut img_table = ImageTable::new();
    let mut all_rendered_texts = Vec::new();
    let t = tree.lock().unwrap();
    assert!(
        t.window_roots.len() >= 3,
        "expected desktop + statusbar + assistive button window roots, got {}",
        t.window_roots.len()
    );
    let opened_ids: Vec<String> = t
        .window_commands
        .iter()
        .filter_map(|(_, cmd)| match cmd {
            nsh_core::desktop::DesktopCommand::OpenWindow(o) => Some(o.options.id.clone()),
            _ => None,
        })
        .collect();
    assert!(
        opened_ids.iter().any(|id| id == "mobile-assistive"),
        "expected right-edge mobile-assistive circular control window; got {opened_ids:?}"
    );
    assert!(
        !opened_ids.iter().any(|id| id == "mobile-gesturebar"),
        "bottom mobile-gesturebar must be removed; got {opened_ids:?}"
    );
    for &root in &t.window_roots {
        let frame = paint_root(&t, root, (420.0, 912.0), true, &text_engine, None, &mut src_images, &mut img_table);
        for txt in all_texts(&frame) {
            all_rendered_texts.push(txt.to_string());
        }
    }
    assert!(
        all_rendered_texts.iter().any(|s| s.contains("Studio 3D")),
        "expected registry app 'Studio 3D' on HomeScreen; got {all_rendered_texts:?}"
    );
    assert!(
        !all_rendered_texts.iter().any(|s| s == "Recents" || s == "Control"),
        "collapsed AssistiveButton must not render Recents/Control text labels; got {all_rendered_texts:?}"
    );
}

#[test]
fn responsive_apps_adapt_cleanly_across_iphone_air_ipad_and_pc() {
    use nsh_engine::HostChannel;
    use serde_json::json;

    let manifest_dir = std::path::PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    let apps = [
        ("hello", "../../apps/hello/App.tsx"),
        ("finder", "../../apps/finder/App.tsx"),
        ("settings", "../../apps/settings/App.tsx"),
        ("studio3d", "../../apps/studio3d/App.tsx"),
        ("music", "../../apps/music/App.tsx"),
        ("video", "../../apps/video/App.tsx"),
        ("prism", "../../apps/prism/App.tsx"),
    ];
    let viewports: &[(&str, u32, u32)] = &[
        ("iphone_air", 420, 856),
        ("ipad_portrait", 768, 1024),
        ("desktop_pc", 1280, 800),
    ];

    for (name, rel_path) in apps {
        let entry = manifest_dir.join(rel_path);
        let built = bundle_app_with_shared(&entry)
            .unwrap_or_else(|e| panic!("bundle {name} failed: {e}"));

        for &(vp_name, vw, vh) in viewports {
            let sub_cmds: Arc<Mutex<Vec<String>>> = Arc::new(Mutex::new(Vec::new()));
            let sub_cmds_cl = sub_cmds.clone();

            let host = HostChannel::new();
            host.handle("ewok.fs.list", |call| {
                call.resolve(json!({
                    "ok": true,
                    "path": "/",
                    "entries": [
                        { "name": "bin", "kind": "dir", "size": 0, "mode": 0o755 },
                        { "name": "etc", "kind": "dir", "size": 0, "mode": 0o755 },
                        { "name": "README.md", "kind": "file", "size": 512, "mode": 0o644 }
                    ]
                }));
            });
            host.handle("ewok.fs.read", |call| {
                call.resolve(json!({ "ok": false }));
            });
            host.handle("ewok.fs.write", |call| {
                call.resolve(json!({ "ok": true }));
            });
            host.handle("ewok.display.info", move |call| {
                call.resolve(json!({
                    "width": vw, "height": vh, "scale": 2.0, "rotation": 0,
                    "shape": "rect", "radius": 0,
                    "safe": { "x": 0, "y": 0, "width": vw, "height": vh }
                }));
            });
            host.handle("ewok.wm.list", |call| {
                call.resolve(json!({ "ok": true, "windows": [] }));
            });
            host.handle("ewok.wm.subscribe", |call| {
                call.resolve(json!({ "windows": [] }));
            });
            host.handle("ewok.wm.caps", |call| {
                call.resolve(json!({ "ok": true, "deskVersion": "1.3", "g2dAvailable": true }));
            });
            host.handle("ewok.window.setBackdrop", |call| call.resolve(json!({ "ok": true })));
            host.handle("ewok.window.setRegions", |call| call.resolve(json!({ "ok": true })));
            host.handle("ewok.window.setCapturePreview", |call| call.resolve(json!({ "ok": true })));
            host.handle("ewok.window.setOpacity", |call| call.resolve(json!({ "ok": true })));
            host.handle("ewok.window.setCursor", |call| call.resolve(json!({ "ok": true })));
            host.handle("ewok.window.self", |call| call.resolve(json!({ "ok": true, "winId": 10 })));
            host.handle("ewok.subsurface.attach", |call| {
                call.resolve(json!({ "ok": true, "id": "sub-1" }));
            });
            host.handle("ewok.subsurface.cmd", move |call| {
                if let Some(c) = call.data().get("cmd").and_then(|v| v.as_str()) {
                    sub_cmds_cl.lock().unwrap().push(c.to_string());
                }
                call.resolve(json!({ "ok": true }));
            });
            host.handle("ewok.subsurface.status", |call| {
                call.resolve(json!({ "ok": true, "fps": 60, "scene": 0, "yaw": 0, "pitch": 0 }));
            });
            host.handle("ewok.subsurface.detach", |call| call.resolve(json!({ "ok": true })));

            let viewport = Size::new(Points(vw as f32), Points(vh as f32));
            let tree = Arc::new(Mutex::new(ViewTree::new(viewport)));
            let sink = TreeSink::new(tree.clone(), Arc::new(|| {}));
            let text_engine = EwokTextEngine::new(None);

            let mut caps = nsh_core::access::Capabilities::all();
            caps.host = vec!["ewok.*".into()];
            let policy = nsh_engine::Policy {
                harden: false,
                declared: Some(caps),
                granted: None,
            };

            let mut cfg = EngineConfig::new(App::Js(Bundle::source(built.clone()).with_policy(policy)));
            cfg.viewport = viewport;
            cfg.environment = ewokos_environment(vw, vh, ColorScheme::Dark);
            cfg.header_heights = NO_NATIVE_HEADER;
            cfg.ui_sets = vec![nsh_base::registry()];
            cfg.cache = CacheOptions::off();
            cfg.host = host.clone();

            let mut engine = LocalEngine::start(cfg, text_engine.clone(), sink)
                .unwrap_or_else(|| panic!("start {name} @ {vp_name} failed"));
            let control = engine.control();
            // Simulate app_host opening the main window sized to the target viewport
            // (matching desktop-mobile auto-maximize on iPhone Air / iPad).
            tree.lock().unwrap().sync_root_sizes(&control);
            if let Some(root) = tree.lock().unwrap().window_roots.iter().next().copied() {
                control.set_root_size(root, viewport, EdgeInsets::default());
            }
            let _ = host.send(
                "ewok.window.resized",
                json!({
                    "width": vw,
                    "height": vh,
                    "physicalWidth": vw * 2,
                    "physicalHeight": vh * 2,
                    "scale": 2.0
                }),
            );
            for _ in 0..4 {
                settle(&tree, &control, &mut engine);
            }

            let mut src_images = SourceImageCache::default();
            let mut img_table = ImageTable::new();
            let frame = {
                let t = tree.lock().unwrap();
                let root = t.window_roots.iter().next().copied().unwrap_or(ROOT_ID);
                paint_root(
                    &t,
                    root,
                    (vw as f32, vh as f32),
                    true,
                    &text_engine,
                    None,
                    &mut src_images,
                    &mut img_table,
                )
            };

            assert!(
                !frame.ops.is_empty(),
                "{name} @ {vp_name} ({vw}x{vh}) painted empty frame"
            );
            // Clip-aware visible horizontal extent check: every visible pixel must
            // stay within the viewport width (scrollable children inside a properly
            // clipped horizontal <Scroll> are bounded by their ClipPush rect).
            let mut clip_stack: Vec<(i32, i32)> = Vec::new();
            let mut max_vis_r = 0i32;
            for op in &frame.ops {
                match *op {
                    DrawCmd::ClipPush { x, w, .. } => {
                        let r = x + w.max(0);
                        let eff = clip_stack
                            .last()
                            .map(|&(cx0, cx1)| (x.max(cx0), r.min(cx1)))
                            .unwrap_or((x, r));
                        clip_stack.push(eff);
                    }
                    DrawCmd::ClipPop => {
                        clip_stack.pop();
                    }
                    DrawCmd::Rect { x, w, .. }
                    | DrawCmd::Gradient { x, w, .. }
                    | DrawCmd::Border { x, w, .. } => {
                        let mut r = x + w;
                        if let Some(&(_, cx1)) = clip_stack.last() {
                            r = r.min(cx1);
                        }
                        max_vis_r = max_vis_r.max(r);
                    }
                    _ => {}
                }
            }
            assert!(
                max_vis_r <= vw as i32 + 2,
                "{name} @ {vp_name} ({vw}x{vh}) overflowed horizontally: max_vis_r={max_vis_r} > {vw}"
            );

            // Verify Studio 3D expands its subsurface rect when resized to wide viewports
            if name == "studio3d" && vw >= 1200 {
                let cmds = sub_cmds.lock().unwrap();
                let wide_rect = cmds.iter().any(|c| {
                    let parts: Vec<&str> = c.split_whitespace().collect();
                    parts.first() == Some(&"rect")
                        && parts.get(3).and_then(|s| s.parse::<i32>().ok()).unwrap_or(0) >= 900
                });
                assert!(
                    wide_rect,
                    "studio3d @ {vp_name} ({vw}x{vh}) must send wide subsurface rect >= 900; cmds={cmds:?}"
                );
            }
        }
    }
}

#[test]
fn desktop_mobile_gestures_control_shade_and_recents_regressions() {
    use nsh_engine::HostChannel;
    use serde_json::json;

    let manifest_dir = std::path::PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    let entry = manifest_dir.join("../../apps/desktop-mobile/App.tsx");
    let built = bundle_app_with_shared(&entry).expect("bundle apps/desktop-mobile/App.tsx");

    let viewport = Size::new(Points(1376.0), Points(1032.0));
    let tree = Arc::new(Mutex::new(ViewTree::new(viewport)));
    let sink = TreeSink::new(tree.clone(), Arc::new(|| {}));
    let text_engine = EwokTextEngine::new(None);

    let grabbed_zones: Arc<Mutex<Vec<String>>> = Arc::new(Mutex::new(Vec::new()));
    let grabbed_cl = grabbed_zones.clone();
    let broadcasts: Arc<Mutex<Vec<serde_json::Value>>> = Arc::new(Mutex::new(Vec::new()));
    let broadcasts_cl = broadcasts.clone();
    let display_cfgs: Arc<Mutex<Vec<serde_json::Value>>> = Arc::new(Mutex::new(Vec::new()));
    let display_cfgs_cl = display_cfgs.clone();

    let host = HostChannel::new();
    host.handle("ewok.wm.setPolicy", |call| call.resolve(json!({ "ok": true })));
    host.handle("ewok.display.info", |call| {
        call.resolve(json!({
            "width": 1376, "height": 1032, "scale": 2.0, "rotation": 0,
            "shape": "rect", "radius": 0,
            "safe": { "x": 0, "y": 0, "width": 1376, "height": 1032 }
        }));
    });
    host.handle("ewok.display.setInsets", |call| call.resolve(json!({ "ok": true })));
    host.handle("ewok.gesture.grab", move |call| {
        if let Some(z) = call.data().get("kind").and_then(|v| v.as_str()) {
            grabbed_cl.lock().unwrap().push(z.to_string());
        }
        call.resolve(json!({ "ok": true, "grabId": 1 }));
    });
    host.handle("ewok.wm.subscribe", |call| call.resolve(json!({ "windows": [] })));
    host.handle("ewok.wm.list", |call| call.resolve(json!({ "ok": true, "windows": [] })));
    host.handle("ewok.wm.action", |call| call.resolve(json!({ "ok": true })));
    host.handle("ewok.apps.list", |call| {
        call.resolve(json!({
            "ok": true,
            "apps": [
                { "id": "com.ewokos.settings", "shortId": "settings", "name": "Settings", "role": "app", "path": "/apps/settings", "icon": "settings", "category": "system", "formFactors": ["mobile", "tablet"], "orientation": "any", "launchMode": "singleInstance", "dockOrder": 10, "pinned": true, "accent": "#64748b", "native": false }
            ]
        }));
    });
    host.handle("ewok.fs.read", |call| call.resolve(json!({ "ok": false })));
    host.handle("ewok.fs.write", |call| call.resolve(json!({ "ok": true })));
    host.handle("ewok.fs.list", |call| {
        call.resolve(json!({
            "ok": true,
            "entries": [
                { "name": "01-Sleepy-Cat-Alejandro-Magana.mp3", "kind": "file", "size": 1000 },
                { "name": "02-Sweet-September-Arulo.mp3", "kind": "file", "size": 1000 }
            ]
        }));
    });
    let audio_attaches: Arc<Mutex<Vec<serde_json::Value>>> = Arc::new(Mutex::new(Vec::new()));
    let audio_attaches_cl = audio_attaches.clone();
    host.handle("ewok.subsurface.attach", move |call| {
        audio_attaches_cl.lock().unwrap().push(call.data().clone());
        call.resolve(json!({ "ok": true, "id": "cc_audio_1" }));
    });
    let audio_cmds: Arc<Mutex<Vec<String>>> = Arc::new(Mutex::new(Vec::new()));
    let audio_cmds_cl = audio_cmds.clone();
    host.handle("ewok.subsurface.cmd", move |call| {
        if let Some(cmd) = call.data().get("cmd").and_then(|v| v.as_str()) {
            audio_cmds_cl.lock().unwrap().push(cmd.to_string());
        }
        call.resolve(json!({ "ok": true }));
    });
    host.handle("ewok.subsurface.detach", |call| call.resolve(json!({ "ok": true })));
    let start_moves: Arc<Mutex<Vec<serde_json::Value>>> = Arc::new(Mutex::new(Vec::new()));
    let start_moves_cl = start_moves.clone();
    host.handle("ewok.window.startMove", move |call| {
        start_moves_cl.lock().unwrap().push(call.data().clone());
        call.resolve(json!({ "ok": true, "rc": 0 }));
    });
    host.handle("ewok.window.background", |call| call.resolve(serde_json::Value::Null));
    host.handle("ewok.settings.broadcast", move |call| {
        broadcasts_cl.lock().unwrap().push(call.data().clone());
        call.resolve(json!({ "ok": true }));
    });
    host.handle("ewok.display.setConfig", move |call| {
        display_cfgs_cl.lock().unwrap().push(call.data().clone());
        call.resolve(json!({ "ok": true }));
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
    cfg.environment = ewokos_environment(1376, 1032, ColorScheme::Dark);
    cfg.header_heights = NO_NATIVE_HEADER;
    cfg.ui_sets = vec![nsh_base::registry()];
    cfg.cache = CacheOptions::off();
    cfg.host = host.clone();

    let mut engine = LocalEngine::start(cfg, text_engine.clone(), sink)
        .expect("start desktop-mobile for regression test");
    let control = engine.control();
    for _ in 0..5 {
        settle(&tree, &control, &mut engine);
    }

    // 1. All 3 edge gesture zones grabbed (bottom, top, left)
    {
        let z = grabbed_zones.lock().unwrap();
        assert!(z.iter().any(|s| s == "edge_bottom"), "missing edge_bottom grab: {z:?}");
        assert!(z.iter().any(|s| s == "edge_top"), "missing edge_top grab: {z:?}");
        assert!(z.iter().any(|s| s == "edge_left"), "missing edge_left grab: {z:?}");
    }

    // Helper: collect all rendered text across all window roots
    let collect_all_texts = |tree: &Arc<Mutex<ViewTree>>| -> Vec<String> {
        let mut src_images = SourceImageCache::default();
        let mut img_table = ImageTable::new();
        let mut out = Vec::new();
        let t = tree.lock().unwrap();
        for &root in &t.window_roots {
            let frame = paint_root(
                &t,
                root,
                (1376.0, 1032.0),
                true,
                &text_engine,
                None,
                &mut src_images,
                &mut img_table,
            );
            for txt in all_texts(&frame) {
                out.push(txt.to_string());
            }
        }
        out
    };

    // Capture the mobile-assistive window root for drag & snap regression checks below.
    let assistive_root = {
        let mut t = tree.lock().unwrap();
        std::mem::take(&mut t.window_commands)
            .into_iter()
            .find_map(|(root, cmd)| match cmd {
                nsh_core::desktop::DesktopCommand::OpenWindow(o)
                    if o.options.id == "mobile-assistive" =>
                {
                    Some(root)
                }
                _ => None,
            })
            .expect("mobile-assistive panel window must be opened at startup")
    };
    control.set_root_size(
        assistive_root,
        Size::new(Points(54.0), Points(54.0)),
        EdgeInsets::default(),
    );
    for _ in 0..2 {
        settle(&tree, &control, &mut engine);
    }

    // 2. Long swipe-up from edge_bottom with 0 apps must auto-return Home and
    //    NEVER open the mobile-recents overlay (no empty-state prompt).
    {
        let mut t = tree.lock().unwrap();
        t.window_commands.clear();
    }
    let _ = host.send(
        "ewok.gesture",
        json!({ "kind": "edge_bottom", "phase": "end", "x": 688, "y": 900, "dx": 0, "dy": -160 }),
    );
    for _ in 0..3 {
        settle(&tree, &control, &mut engine);
    }
    {
        let t = tree.lock().unwrap();
        let opened_recents = t.window_commands.iter().any(|(_, cmd)| {
            matches!(cmd, nsh_core::desktop::DesktopCommand::OpenWindow(o) if o.options.id == "mobile-recents")
        });
        assert!(
            !opened_recents,
            "Recents must not open when there are no recent apps"
        );
    }
    let recents_texts = collect_all_texts(&tree);
    assert!(
        !recents_texts.iter().any(|s| s.contains("No Recent Apps")),
        "RecentsOverlay must never show empty-state 'No Recent Apps' prompt; got {recents_texts:?}"
    );

    // 2b. Dragging mobile-assistive invokes ewok.window.startMove (without opening menu)
    //     and receiving ewok.window.moved on the left half snaps it to the left edge (x=16).
    {
        let mut drag_input = InputController::new();
        drag_input.set_root(assistive_root);
        {
            let mut t = tree.lock().unwrap();
            drag_input.handle_pointer(&mut t, &control, PointerAction::Down, 27, 27, 1, WireModifiers::default());
        }
        settle(&tree, &control, &mut engine);
        {
            let mut t = tree.lock().unwrap();
            drag_input.handle_pointer(&mut t, &control, PointerAction::Move, 15, 27, 1, WireModifiers::default());
        }
        for _ in 0..3 {
            settle(&tree, &control, &mut engine);
        }
        let moves = start_moves.lock().unwrap();
        assert!(
            moves.iter().any(|m| m.get("window").and_then(|v| v.as_str()) == Some("mobile-assistive")),
            "dragging mobile-assistive must invoke ewok.window.startMove; got {moves:?}"
        );
    }
    {
        let mut t = tree.lock().unwrap();
        t.window_commands.clear();
    }
    let _ = host.send(
        "ewok.window.moved",
        json!({ "window": "mobile-assistive", "x": 120, "y": 260, "width": 54, "height": 54 }),
    );
    for _ in 0..3 {
        settle(&tree, &control, &mut engine);
    }
    {
        let t = tree.lock().unwrap();
        let snapped_left = t.window_commands.iter().any(|(root, cmd)| {
            *root == assistive_root
                && matches!(
                    cmd,
                    nsh_core::desktop::DesktopCommand::Request(
                        nsh_core::desktop::WindowRequest::SetBounds(frame)
                    ) if frame.x.is_some_and(|x| (x.0 - 16.0).abs() <= 1.0)
                        && frame.y.is_some_and(|y| (y.0 - 260.0).abs() <= 1.0)
                )
        });
        assert!(
            snapped_left,
            "dropping mobile-assistive on the left half must snap to x=16; cmds={:?}",
            t.window_commands
        );
    }

    // 3. Swipe-down from top-right edge_top opens ControlShade; test Appearance & Orientation toggles
    {
        let mut t = tree.lock().unwrap();
        t.window_commands.clear();
    }
    let _ = host.send(
        "ewok.gesture",
        json!({ "kind": "edge_top", "phase": "end", "x": 1150, "y": 90, "dx": 0, "dy": 90 }),
    );
    for _ in 0..3 {
        settle(&tree, &control, &mut engine);
    }

    let (shade_root, shade_size) = {
        let mut t = tree.lock().unwrap();
        std::mem::take(&mut t.window_commands)
            .into_iter()
            .find_map(|(root, cmd)| match cmd {
                nsh_core::desktop::DesktopCommand::OpenWindow(o) if o.options.id == "mobile-shade" => {
                    Some((
                        root,
                        o.options
                            .default_size
                            .unwrap_or(Size::new(Points(368.0), Points(424.0))),
                    ))
                }
                _ => None,
            })
            .expect("edge_top swipe_down must open mobile-shade window")
    };
    control.set_root_size(shade_root, shade_size, EdgeInsets::default());
    for _ in 0..3 {
        settle(&tree, &control, &mut engine);
    }

    let mut input = InputController::new();
    input.set_root(shade_root);

    // Helper: compute absolute window center (cx, cy) of an accessible node inside shade_root.
    let find_a11y_center = |tree: &Arc<Mutex<ViewTree>>, needle: &str| -> Option<(i32, i32)> {
        let t = tree.lock().unwrap();
        fn walk(
            t: &ViewTree,
            id: nsh_core::NodeId,
            ox: f32,
            oy: f32,
            needle: &str,
        ) -> Option<(i32, i32)> {
            let node = t.nodes.get(&id)?;
            let fx = ox + node.frame.origin.x.0;
            let fy = oy + node.frame.origin.y.0;
            if node
                .props
                .accessibility
                .label
                .as_deref()
                .is_some_and(|l| l == needle || (needle.len() > 5 && l.contains(needle)))
            {
                let cx = (fx + node.frame.size.width.0 * 0.5).round() as i32;
                let cy = (fy + node.frame.size.height.0 * 0.5).round() as i32;
                return Some((cx, cy));
            }
            for &child in &node.children {
                if let Some(hit) = walk(t, child, fx, fy, needle) {
                    return Some(hit);
                }
            }
            None
        }
        walk(&t, shade_root, 0.0, 0.0, needle)
    };

    let click_a11y = |input: &mut InputController, needle: &str, engine: &mut LocalEngine<EwokTextEngine>| {
        let (cx, cy) = find_a11y_center(&tree, needle)
            .unwrap_or_else(|| panic!("expected accessible control '{needle}' in ControlShade"));
        {
            let mut t = tree.lock().unwrap();
            input.handle_pointer(&mut t, &control, PointerAction::Down, cx, cy, 1, WireModifiers::default());
            input.handle_pointer(&mut t, &control, PointerAction::Up, cx, cy, 1, WireModifiers::default());
        }
        for _ in 0..3 {
            settle(&tree, &control, engine);
        }
    };

    // Paint iPadOS Control Center and verify key modules render cleanly.
    {
        let mut src_images = SourceImageCache::default();
        let mut img_table = ImageTable::new();
        let frame = {
            let t = tree.lock().unwrap();
            paint_root(
                &t,
                shade_root,
                (shade_size.width.0, shade_size.height.0),
                true,
                &text_engine,
                None,
                &mut src_images,
                &mut img_table,
            )
        };
        let texts = all_texts(&frame);
        assert!(
            texts.iter().any(|s| *s == "Not Playing") && texts.iter().any(|s| *s == "Focus"),
            "iPadOS Control Center must render Media & Focus modules; got {texts:?}"
        );
    }

    // Test Control Center real audio playback + track switching + pause
    click_a11y(&mut input, "Play or Pause", &mut engine);
    {
        let att = audio_attaches.lock().unwrap();
        assert!(
            att.iter().any(|v| {
                v.get("kind").and_then(|k| k.as_str()) == Some("audio")
                    && v.get("media")
                        .and_then(|m| m.as_str())
                        .is_some_and(|m| m.contains("01-Sleepy-Cat"))
            }),
            "Play button must attach headless /bin/desk-audio subsurface; got {att:?}"
        );
        let cmds = audio_cmds.lock().unwrap();
        assert!(
            cmds.iter().any(|c| c == "visible 0") && cmds.iter().any(|c| c.starts_with("volume ")),
            "Play must hide audio visualizer and sync volume; got {cmds:?}"
        );
    }
    // Tap Next Track -> must load track #2 and update displayed title to Sweet September
    click_a11y(&mut input, "Next Track", &mut engine);
    {
        let cmds = audio_cmds.lock().unwrap();
        assert!(
            cmds.iter().any(|c| c.contains("load /usr/media/audio/02-Sweet-September")),
            "Next Track must send load command for track #2; got {cmds:?}"
        );
        let mut src_images = SourceImageCache::default();
        let mut img_table = ImageTable::new();
        let frame = {
            let t = tree.lock().unwrap();
            paint_root(
                &t,
                shade_root,
                (shade_size.width.0, shade_size.height.0),
                true,
                &text_engine,
                None,
                &mut src_images,
                &mut img_table,
            )
        };
        let texts = all_texts(&frame);
        assert!(
            texts.iter().any(|s| *s == "Sweet September"),
            "Next Track must update Now Playing title to Sweet September; got {texts:?}"
        );
    }
    // Tap Pause -> must send pause command
    click_a11y(&mut input, "Play or Pause", &mut engine);
    {
        let cmds = audio_cmds.lock().unwrap();
        assert!(
            cmds.iter().any(|c| c == "pause"),
            "Pause button must send pause command; got {cmds:?}"
        );
    }

    // Toggle Wi-Fi & Bluetooth from iPadOS 2x2 Connectivity circle module
    click_a11y(&mut input, "Wi-Fi", &mut engine);
    click_a11y(&mut input, "Bluetooth", &mut engine);
    {
        let b = broadcasts.lock().unwrap();
        assert!(
            b.iter().any(|v| v.get("wifiEnabled").and_then(|x| x.as_bool()) == Some(false)),
            "ControlShade Wi-Fi circle must broadcast wifiEnabled=false; got {b:?}"
        );
        assert!(
            b.iter().any(|v| v.get("bluetoothEnabled").and_then(|x| x.as_bool()) == Some(false)),
            "ControlShade Bluetooth circle must broadcast bluetoothEnabled=false; got {b:?}"
        );
    }

    click_a11y(&mut input, "Switch to Light Mode", &mut engine);
    {
        let b = broadcasts.lock().unwrap();
        assert!(
            b.iter().any(|v| {
                v.get("theme").and_then(|t| t.as_str()) == Some("apple-light")
                    && v.get("colorScheme").and_then(|c| c.as_str()) == Some("light")
            }),
            "ControlShade Appearance tile must broadcast apple-light + light; got {b:?}"
        );
    }

    click_a11y(&mut input, "Rotate display", &mut engine);
    // Simulate display rotating to 90° (app_host.refresh_display emits ewok.connected),
    // then click Rotate display again -> must request 180°
    let _ = host.send(
        "ewok.connected",
        json!({
            "display": {
                "width": 1032, "height": 1376, "scale": 2.0, "rotation": 90,
                "shape": "rect", "radius": 0,
                "safe": { "x": 0, "y": 0, "width": 1032, "height": 1376 }
            }
        }),
    );
    for _ in 0..3 {
        settle(&tree, &control, &mut engine);
    }
    click_a11y(&mut input, "Rotate display", &mut engine);
    {
        let cfgs = display_cfgs.lock().unwrap();
        let rots: Vec<i64> = cfgs
            .iter()
            .filter_map(|v| v.get("rotation").and_then(|r| r.as_i64()))
            .collect();
        assert!(
            rots.contains(&90) && rots.contains(&180),
            "ControlShade Orientation toggle must advance 0->90->180; got rotations={rots:?}"
        );
    }
}

#[test]
fn responsive_reads_nested_ewok_connected_display() {
    use nsh_engine::HostChannel;
    use serde_json::json;

    let manifest_dir = std::path::PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    let entry = manifest_dir.join("../../apps/hello/App.tsx");
    let built = bundle_app_with_shared(&entry).expect("bundle apps/hello/App.tsx");

    let viewport = Size::new(Points(420.0), Points(856.0));
    let tree = Arc::new(Mutex::new(ViewTree::new(viewport)));
    let sink = TreeSink::new(tree.clone(), Arc::new(|| {}));
    let text_engine = EwokTextEngine::new(None);

    let host = HostChannel::new();
    host.handle("ewok.display.info", |call| {
        call.resolve(json!({ "width": 420, "height": 856, "scale": 3.0, "rotation": 0 }));
    });
    host.handle("ewok.fs.read", |call| call.resolve(json!({ "ok": false })));
    host.handle("ewok.window.setBackdrop", |call| call.resolve(json!({ "ok": true })));

    let mut caps = nsh_core::access::Capabilities::all();
    caps.host = vec!["ewok.*".into()];
    let policy = nsh_engine::Policy {
        harden: false,
        declared: Some(caps),
        granted: None,
    };

    let mut cfg = EngineConfig::new(App::Js(Bundle::source(built).with_policy(policy)));
    cfg.viewport = viewport;
    cfg.environment = ewokos_environment(420, 856, ColorScheme::Dark);
    cfg.header_heights = NO_NATIVE_HEADER;
    cfg.ui_sets = vec![nsh_base::registry()];
    cfg.cache = CacheOptions::off();
    cfg.host = host.clone();

    let mut engine = LocalEngine::start(cfg, text_engine.clone(), sink).expect("start hello");
    let control = engine.control();
    // Send nested ewok.connected payload matching runtime app_host.rs format
    let _ = host.send(
        "ewok.connected",
        json!({
            "display": { "width": 420, "height": 856, "scale": 3.0, "rotation": 0 }
        }),
    );
    for _ in 0..4 {
        settle(&tree, &control, &mut engine);
    }

    let mut src_images = SourceImageCache::default();
    let mut img_table = ImageTable::new();
    let t = tree.lock().unwrap();
    let root = t.window_roots.iter().next().copied().unwrap_or(ROOT_ID);
    let frame = paint_root(&t, root, (420.0, 856.0), true, &text_engine, None, &mut src_images, &mut img_table);
    assert!(!frame.ops.is_empty(), "hello app should paint after nested ewok.connected");
}

#[test]
fn settings_compact_ios_grouped_list_pushes_detail_and_navigates_back() {
    use nsh_engine::HostChannel;
    use serde_json::json;

    let manifest_dir = std::path::PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    let entry = manifest_dir.join("../../apps/settings/App.tsx");
    let built = bundle_app_with_shared(&entry).expect("bundle apps/settings/App.tsx");

    let viewport = Size::new(Points(420.0), Points(856.0));
    let tree = Arc::new(Mutex::new(ViewTree::new(viewport)));
    let sink = TreeSink::new(tree.clone(), Arc::new(|| {}));
    let text_engine = EwokTextEngine::new(None);

    let host = HostChannel::new();
    host.handle("ewok.display.info", |call| {
        call.resolve(json!({ "width": 420, "height": 856, "scale": 3.0, "rotation": 0 }));
    });
    host.handle("ewok.gpu.info", |call| call.resolve(json!({ "g2d": false })));
    host.handle("ewok.session.info", |call| {
        call.resolve(json!({ "mode": "mobile", "shell": "/apps/desktop-mobile" }));
    });
    host.handle("ewok.fs.read", |call| {
        let p = call.data().get("path").and_then(|v| v.as_str()).unwrap_or("");
        if p == "/etc/desk/settings.json" {
            call.resolve(json!({
                "ok": true,
                "content": r##"{"theme":"macos-dark","accent":"#0A84FF","wallpaper":"sonoma","wifiEnabled":true,"wifiNetwork":"EwokNet-5G","bluetoothEnabled":true}"##
            }));
        } else {
            call.resolve(json!({ "ok": false }));
        }
    });
    host.handle("ewok.fs.write", |call| call.resolve(json!({ "ok": true })));
    host.handle("ewok.window.selfId", |call| call.resolve(json!({ "winId": 10 })));
    host.handle("ewok.window.setBackdrop", |call| call.resolve(json!({ "ok": true })));
    host.handle("ewok.settings.broadcast", |call| call.resolve(json!({ "ok": true })));
    host.handle("ewok.net.info", |call| {
        call.resolve(json!({
            "ok": true,
            "available": true,
            "connected": true,
            "kind": "ethernet",
            "interface": "/dev/net0",
            "linkDev": "/dev/eth0",
            "ip": "192.168.31.88",
            "netmask": "255.255.255.0",
            "gateway": "192.168.31.1",
            "broadcast": "192.168.31.255",
            "mac": "52:54:00:12:34:56",
            "interfaces": []
        }));
    });
    host.handle("ewok.wifi.state", |call| {
        call.resolve(json!({
            "ok": true,
            "available": false,
            "connected": false,
            "state": "unavailable",
            "ssid": "",
            "reason": "No Wi-Fi hardware (/dev/wl0 not mounted)"
        }));
    });
    host.handle("ewok.wifi.list", |call| {
        call.resolve(json!({ "ok": true, "available": false, "networks": [] }));
    });
    host.handle("ewok.bt.state", |call| {
        call.resolve(json!({
            "ok": true,
            "available": false,
            "powered": false,
            "ready": false,
            "scanning": false,
            "deviceCount": 0,
            "pending": 0,
            "reason": "No Bluetooth adapter (/dev/bt0 not mounted)"
        }));
    });
    host.handle("ewok.bt.devices", |call| {
        call.resolve(json!({ "ok": true, "available": false, "devices": [] }));
    });

    let manifest_raw = std::fs::read_to_string(manifest_dir.join("../../apps/settings/nsh.json"))
        .expect("read apps/settings/nsh.json");
    let manifest_json: serde_json::Value =
        serde_json::from_str(&manifest_raw).expect("parse apps/settings/nsh.json");
    let (caps, dropped) = nsh_core::access::Capabilities::from_json_lenient(
        manifest_json.get("capabilities").expect("capabilities block"),
    )
    .expect("parse settings capabilities");
    assert!(dropped.is_empty(), "settings capabilities must have no dropped keys: {dropped:?}");
    let policy = nsh_engine::Policy {
        harden: false,
        declared: Some(caps),
        granted: None,
    };

    let mut cfg = EngineConfig::new(App::Js(Bundle::source(built).with_policy(policy)));
    cfg.viewport = viewport;
    cfg.environment = ewokos_environment(420, 856, ColorScheme::Dark);
    cfg.header_heights = NO_NATIVE_HEADER;
    cfg.ui_sets = vec![nsh_base::registry()];
    cfg.cache = CacheOptions::off();
    cfg.host = host.clone();

    let mut engine = LocalEngine::start(cfg, text_engine.clone(), sink).expect("start settings");
    let control = engine.control();
    let root = {
        let t = tree.lock().unwrap();
        t.window_roots.iter().next().copied().unwrap_or(ROOT_ID)
    };
    control.set_root_size(root, viewport, EdgeInsets::default());
    let _ = host.send(
        "ewok.window.resized",
        json!({ "width": 420, "height": 856, "scale": 3.0 }),
    );
    for _ in 0..5 {
        settle(&tree, &control, &mut engine);
    }

    // 1. Compact iPhone Settings must NOT use a horizontal top tab bar.
    {
        let t = tree.lock().unwrap();
        let has_hscroll = t
            .nodes
            .values()
            .any(|n| n.kind == nsh_core::ViewKind::Scroll && n.scroll.horizontal);
        assert!(
            !has_hscroll,
            "compact Settings must use iOS grouped list, NOT a horizontal top tab bar"
        );
    }

    let mut src_images = SourceImageCache::default();
    let mut img_table = ImageTable::new();
    let frame_root = {
        let t = tree.lock().unwrap();
        paint_root(&t, root, (420.0, 856.0), true, &text_engine, None, &mut src_images, &mut img_table)
    };
    let root_texts = all_texts(&frame_root);
    for required in ["Settings", "Wi-Fi", "Bluetooth", "Appearance", "Wallpaper", "General", "About"] {
        assert!(
            root_texts.iter().any(|s| *s == required),
            "compact iOS Settings root list must include '{required}'; got {root_texts:?}"
        );
    }

    // 2. Tap "Wi-Fi" row -> push-slide into Wi-Fi detail screen with iOS back nav bar.
    let (wx, wy) = find_text_xy(&frame_root, "Wi-Fi").expect("Wi-Fi row");
    let mut input = InputController::new();
    input.set_root(root);
    {
        let mut t = tree.lock().unwrap();
        input.handle_pointer(&mut t, &control, PointerAction::Down, wx + 12, wy + 4, 1, WireModifiers::default());
        input.handle_pointer(&mut t, &control, PointerAction::Up, wx + 12, wy + 4, 1, WireModifiers::default());
    }
    for _ in 0..8 {
        std::thread::sleep(std::time::Duration::from_millis(40));
        settle(&tree, &control, &mut engine);
    }

    let frame_wifi = {
        let t = tree.lock().unwrap();
        paint_root(&t, root, (420.0, 856.0), true, &text_engine, None, &mut src_images, &mut img_table)
    };
    let wifi_texts = all_texts(&frame_wifi);
    assert!(
        wifi_texts.iter().any(|s| s.contains("192.168.31.88"))
            && wifi_texts.iter().any(|s| s.contains("NETWORK DETAILS")),
        "tapping Wi-Fi must push live network detail view; got {wifi_texts:?}"
    );

    // 3. Tap back button ("Settings" in top nav bar) -> pop back to root list.
    let (bx, by) = frame_wifi
        .ops
        .iter()
        .find_map(|op| match op {
            DrawCmd::Text { x, y, text, .. } if text.as_ref() == "Settings" && *x > 0 && *y < 60 => {
                Some((*x, *y))
            }
            _ => None,
        })
        .expect("back button 'Settings' in top iOS nav bar");
    {
        let mut t = tree.lock().unwrap();
        input.handle_pointer(&mut t, &control, PointerAction::Down, bx + 10, by + 6, 1, WireModifiers::default());
        input.handle_pointer(&mut t, &control, PointerAction::Up, bx + 10, by + 6, 1, WireModifiers::default());
    }
    for _ in 0..8 {
        std::thread::sleep(std::time::Duration::from_millis(40));
        settle(&tree, &control, &mut engine);
    }

    let frame_back = {
        let t = tree.lock().unwrap();
        paint_root(&t, root, (420.0, 856.0), true, &text_engine, None, &mut src_images, &mut img_table)
    };
    let (abx, aby) = find_text_xy(&frame_back, "About")
        .unwrap_or_else(|| panic!("back navigation must return to root list with 'About'; got {:?}", all_texts(&frame_back)));

    // 4. Tap "About" -> push About detail view with device info.
    {
        let mut t = tree.lock().unwrap();
        input.handle_pointer(&mut t, &control, PointerAction::Down, abx + 12, aby + 4, 1, WireModifiers::default());
        input.handle_pointer(&mut t, &control, PointerAction::Up, abx + 12, aby + 4, 1, WireModifiers::default());
    }
    for _ in 0..8 {
        std::thread::sleep(std::time::Duration::from_millis(40));
        settle(&tree, &control, &mut engine);
    }

    let frame_about = {
        let t = tree.lock().unwrap();
        paint_root(&t, root, (420.0, 856.0), true, &text_engine, None, &mut src_images, &mut img_table)
    };
    let about_texts = all_texts(&frame_about);
    assert!(
        about_texts.iter().any(|s| s.contains("DEVICE INFORMATION"))
            && about_texts.iter().any(|s| s.contains("EwokOS")),
        "tapping About must push About device information view; got {about_texts:?}"
    );
}

#[test]
fn desktop_mobile_recents_ios_cards_tap_switch_and_swipe_up_dismiss() {
    use nsh_engine::HostChannel;
    use serde_json::json;

    let manifest_dir = std::path::PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    let entry = manifest_dir.join("../../apps/desktop-mobile/App.tsx");
    let built = bundle_app_with_shared(&entry).expect("bundle apps/desktop-mobile/App.tsx");

    let viewport = Size::new(Points(420.0), Points(912.0));
    let tree = Arc::new(Mutex::new(ViewTree::new(viewport)));
    let sink = TreeSink::new(tree.clone(), Arc::new(|| {}));
    let text_engine = EwokTextEngine::new(None);

    let wm_activations: Arc<Mutex<Vec<u64>>> = Arc::new(Mutex::new(Vec::new()));
    let wm_closes: Arc<Mutex<Vec<u64>>> = Arc::new(Mutex::new(Vec::new()));
    let wm_list_state: Arc<Mutex<serde_json::Value>> = Arc::new(Mutex::new(json!([
        { "id": 11, "title": "Settings", "app": "settings", "state": "maximized", "focused": true, "mapped": true },
        { "id": 12, "title": "Calculator", "app": "calculator", "state": "maximized", "focused": false, "mapped": true },
        { "id": 13, "title": "Notes", "app": "notes", "state": "maximized", "focused": false, "mapped": true }
    ])));

    let host = HostChannel::new();
    let list_for_sub = wm_list_state.clone();
    host.handle("ewok.wm.subscribe", move |call| {
        let windows = list_for_sub.lock().unwrap().clone();
        call.resolve(json!({ "windows": windows }));
    });
    let list_for_handler = wm_list_state.clone();
    host.handle("ewok.wm.list", move |call| {
        let windows = list_for_handler.lock().unwrap().clone();
        call.resolve(json!({ "ok": true, "windows": windows }));
    });
    let act_log = wm_activations.clone();
    host.handle("ewok.wm.activate", move |call| {
        if let Some(id) = call.data().get("id").and_then(|v| v.as_u64()) {
            act_log.lock().unwrap().push(id);
        }
        call.resolve(json!({ "ok": true }));
    });
    let close_log = wm_closes.clone();
    host.handle("ewok.wm.close", move |call| {
        if let Some(id) = call.data().get("id").and_then(|v| v.as_u64()) {
            close_log.lock().unwrap().push(id);
        }
        call.resolve(json!({ "ok": true }));
    });
    let wm_minimizes: Arc<Mutex<Vec<u64>>> = Arc::new(Mutex::new(Vec::new()));
    let min_log = wm_minimizes.clone();
    host.handle("ewok.wm.minimize", move |call| {
        if let Some(id) = call.data().get("id").and_then(|v| v.as_u64()) {
            min_log.lock().unwrap().push(id);
        }
        call.resolve(json!({ "ok": true }));
    });
    host.handle("ewok.wm.restore", |call| call.resolve(json!({ "ok": true })));
    host.handle("ewok.wm.setPolicy", |call| call.resolve(json!({ "ok": true })));
    host.handle("ewok.display.setInsets", |call| call.resolve(json!({ "ok": true })));
    host.handle("ewok.window.background", |call| call.resolve(serde_json::Value::Null));
    host.handle("ewok.gesture.setEdgeGrab", |call| call.resolve(json!({ "ok": true, "grabId": 1 })));
    host.handle("ewok.display.info", |call| {
        call.resolve(json!({ "width": 420, "height": 912, "scale": 3.0, "rotation": 0 }));
    });
    host.handle("ewok.apps.list", |call| {
        call.resolve(json!({
            "apps": [
                { "id": "settings", "shortId": "settings", "name": "Settings", "icon": "settings", "entry": "/apps/settings" },
                { "id": "calculator", "shortId": "calculator", "name": "Calculator", "icon": "calculator", "entry": "/apps/calculator" }
            ]
        }));
    });
    host.handle("ewok.fs.read", |call| call.resolve(json!({ "ok": false })));
    host.handle("ewok.fs.write", |call| call.resolve(json!({ "ok": true })));
    host.handle("ewok.window.setBackdrop", |call| call.resolve(json!({ "ok": true })));
    host.handle("ewok.window.setBounds", |call| call.resolve(json!({ "ok": true })));

    let mut caps = nsh_core::access::Capabilities::all();
    caps.host = vec!["ewok.*".into()];
    let policy = nsh_engine::Policy {
        harden: false,
        declared: Some(caps),
        granted: None,
    };

    let mut cfg = EngineConfig::new(App::Js(Bundle::source(built).with_policy(policy)));
    cfg.viewport = viewport;
    cfg.environment = ewokos_environment(420, 912, ColorScheme::Dark);
    cfg.header_heights = NO_NATIVE_HEADER;
    cfg.ui_sets = vec![nsh_base::registry()];
    cfg.cache = CacheOptions::off();
    cfg.host = host.clone();

    let mut engine = LocalEngine::start(cfg, text_engine.clone(), sink).expect("start desktop-mobile");
    let control = engine.control();
    let _ = host.send(
        "ewok.connected",
        json!({ "display": { "width": 420, "height": 912, "scale": 3.0, "rotation": 0 } }),
    );
    let _ = host.send(
        "ewok.wm.windows",
        json!({ "windows": wm_list_state.lock().unwrap().clone() }),
    );
    for _ in 0..5 {
        settle(&tree, &control, &mut engine);
    }

    // 1. Open Recents via bottom edge swipe-up.
    {
        let mut t = tree.lock().unwrap();
        t.window_commands.clear();
    }
    let _ = host.send(
        "ewok.gesture",
        json!({ "kind": "edge_bottom", "phase": "end", "x": 210, "y": 890, "dx": 0, "dy": -160 }),
    );
    for _ in 0..4 {
        settle(&tree, &control, &mut engine);
    }

    let (recents_root, recents_size) = {
        let mut t = tree.lock().unwrap();
        std::mem::take(&mut t.window_commands)
            .into_iter()
            .find_map(|(root, cmd)| match cmd {
                nsh_core::desktop::DesktopCommand::OpenWindow(o) if o.options.id == "mobile-recents" => {
                    Some((root, o.options.default_size.unwrap_or(Size::new(Points(420.0), Points(880.0)))))
                }
                _ => None,
            })
            .expect("edge_bottom swipe-up with running apps must open mobile-recents")
    };
    control.set_root_size(recents_root, recents_size, EdgeInsets::default());
    for _ in 0..4 {
        settle(&tree, &control, &mut engine);
    }

    let mut src_images = SourceImageCache::default();
    let mut img_table = ImageTable::new();
    let frame = {
        let t = tree.lock().unwrap();
        paint_root(
            &t,
            recents_root,
            (recents_size.width.0, recents_size.height.0),
            true,
            &text_engine,
            None,
            &mut src_images,
            &mut img_table,
        )
    };
    let texts = all_texts(&frame);
    assert!(
        !texts.iter().any(|s| s.contains("Switch to App")),
        "Recents cards must NOT have a 'Switch to App' button; got {texts:?}"
    );
    assert!(
        !texts.iter().any(|s| *s == "×"),
        "Recents cards must NOT have a top-right '×' delete button; got {texts:?}"
    );
    assert!(
        texts.iter().any(|s| *s == "Settings"),
        "Recents must display Settings card; got {texts:?}"
    );

    // 1b. Horizontal swipe left across the Recents carousel must slide smoothly
    //     from Settings (#11) to Calculator (#12) without accidentally activating or closing!
    let (settings_x_before, settings_y_before) = find_text_xy(&frame, "Settings")
        .expect("Settings card title visible before horizontal swipe");
    let mut input = InputController::new();
    input.set_root(recents_root);
    {
        let mut t = tree.lock().unwrap();
        input.handle_pointer(&mut t, &control, PointerAction::Down, 260, 420, 1, WireModifiers::default());
    }
    settle(&tree, &control, &mut engine);
    for x in [220, 170, 110, 60] {
        {
            let mut t = tree.lock().unwrap();
            input.handle_pointer(&mut t, &control, PointerAction::Move, x, 420, 1, WireModifiers::default());
        }
        settle(&tree, &control, &mut engine);
    }
    {
        let mut t = tree.lock().unwrap();
        input.handle_pointer(&mut t, &control, PointerAction::Up, 60, 420, 1, WireModifiers::default());
    }
    for _ in 0..8 {
        std::thread::sleep(std::time::Duration::from_millis(40));
        settle(&tree, &control, &mut engine);
    }
    assert!(
        wm_activations.lock().unwrap().is_empty() && wm_closes.lock().unwrap().is_empty(),
        "horizontal carousel swipe must not accidentally activate or close apps"
    );
    let frame_swiped = {
        let t = tree.lock().unwrap();
        paint_root(
            &t,
            recents_root,
            (recents_size.width.0, recents_size.height.0),
            true,
            &text_engine,
            None,
            &mut src_images,
            &mut img_table,
        )
    };
    let (calc_x_after, _) = find_text_xy(&frame_swiped, "Calculator")
        .expect("Calculator card must be visible after swiping left");
    assert!(
        calc_x_after < 240,
        "swiping left must bring Calculator card into center; calc_x={calc_x_after}, settings_x_before={settings_x_before}, y={settings_y_before}"
    );

    // Swipe right to return smoothly to Settings (#11)
    {
        let mut t = tree.lock().unwrap();
        input.handle_pointer(&mut t, &control, PointerAction::Down, 120, 420, 1, WireModifiers::default());
    }
    settle(&tree, &control, &mut engine);
    for x in [170, 230, 290, 340] {
        {
            let mut t = tree.lock().unwrap();
            input.handle_pointer(&mut t, &control, PointerAction::Move, x, 420, 1, WireModifiers::default());
        }
        settle(&tree, &control, &mut engine);
    }
    {
        let mut t = tree.lock().unwrap();
        input.handle_pointer(&mut t, &control, PointerAction::Up, 340, 420, 1, WireModifiers::default());
    }
    for _ in 0..8 {
        std::thread::sleep(std::time::Duration::from_millis(40));
        settle(&tree, &control, &mut engine);
    }
    let frame_back = {
        let t = tree.lock().unwrap();
        paint_root(
            &t,
            recents_root,
            (recents_size.width.0, recents_size.height.0),
            true,
            &text_engine,
            None,
            &mut src_images,
            &mut img_table,
        )
    };

    // 2. Swipe UP on the Settings card -> must call ewok.wm.close(11) and NOT activate.
    let (sx, sy) = find_text_xy(&frame_back, "Active")
        .or_else(|| find_text_xy(&frame_back, "Settings"))
        .expect("Settings card text must be present");
    {
        let mut t = tree.lock().unwrap();
        input.handle_pointer(&mut t, &control, PointerAction::Down, sx + 10, sy, 1, WireModifiers::default());
    }
    settle(&tree, &control, &mut engine);
    for step in [20, 50, 95, 145] {
        {
            let mut t = tree.lock().unwrap();
            input.handle_pointer(&mut t, &control, PointerAction::Move, sx + 10, sy - step, 1, WireModifiers::default());
        }
        settle(&tree, &control, &mut engine);
    }
    {
        let mut t = tree.lock().unwrap();
        input.handle_pointer(&mut t, &control, PointerAction::Up, sx + 10, sy - 145, 1, WireModifiers::default());
    }
    for _ in 0..4 {
        settle(&tree, &control, &mut engine);
    }
    assert!(
        wm_closes.lock().unwrap().contains(&11),
        "swiping up on Settings card must close window 11; closes={:?}",
        wm_closes.lock().unwrap()
    );
    assert!(
        wm_activations.lock().unwrap().is_empty(),
        "swiping up on card must NOT activate it; activations={:?}",
        wm_activations.lock().unwrap()
    );

    // 3. Simulate window 11 gone, leaving only Calculator (12). Tapping Calculator card
    //    must immediately activate window 12 and close Recents.
    *wm_list_state.lock().unwrap() = json!([
        { "id": 12, "title": "Calculator", "app": "calculator", "state": "maximized", "focused": false, "mapped": true }
    ]);
    let _ = host.send(
        "ewok.wm.windows",
        json!({ "windows": wm_list_state.lock().unwrap().clone() }),
    );
    for _ in 0..4 {
        settle(&tree, &control, &mut engine);
    }
    let frame2 = {
        let t = tree.lock().unwrap();
        paint_root(
            &t,
            recents_root,
            (recents_size.width.0, recents_size.height.0),
            true,
            &text_engine,
            None,
            &mut src_images,
            &mut img_table,
        )
    };
    let (cx, cy) = find_text_xy(&frame2, "Running")
        .or_else(|| find_text_xy(&frame2, "Calculator"))
        .expect("Calculator card must be centered after Settings closes");
    {
        let mut t = tree.lock().unwrap();
        input.handle_pointer(&mut t, &control, PointerAction::Down, cx + 10, cy, 1, WireModifiers::default());
    }
    settle(&tree, &control, &mut engine);
    {
        let mut t = tree.lock().unwrap();
        input.handle_pointer(&mut t, &control, PointerAction::Up, cx + 10, cy, 1, WireModifiers::default());
    }
    for _ in 0..4 {
        settle(&tree, &control, &mut engine);
    }
    assert!(
        wm_activations.lock().unwrap().contains(&12),
        "tapping Calculator card must directly activate window 12; activations={:?}",
        wm_activations.lock().unwrap()
    );

    // 4. Re-open Recents and tap empty backdrop space (top area y=40): must dismiss Recents
    //    overlay WITHOUT minimizing the currently running app!
    {
        let mut t = tree.lock().unwrap();
        t.window_commands.clear();
    }
    let _ = host.send(
        "ewok.gesture",
        json!({ "kind": "edge_bottom", "phase": "end", "x": 210, "y": 890, "dx": 0, "dy": -160 }),
    );
    for _ in 0..4 {
        settle(&tree, &control, &mut engine);
    }
    let recents_root2 = {
        let mut t = tree.lock().unwrap();
        std::mem::take(&mut t.window_commands)
            .into_iter()
            .find_map(|(root, cmd)| match cmd {
                nsh_core::desktop::DesktopCommand::OpenWindow(o) if o.options.id == "mobile-recents" => Some(root),
                _ => None,
            })
            .expect("edge_bottom swipe-up must reopen mobile-recents")
    };
    control.set_root_size(recents_root2, recents_size, EdgeInsets::default());
    for _ in 0..3 {
        settle(&tree, &control, &mut engine);
    }
    input.set_root(recents_root2);
    {
        let mut t = tree.lock().unwrap();
        t.window_commands.clear();
        input.handle_pointer(&mut t, &control, PointerAction::Down, 210, 40, 1, WireModifiers::default());
    }
    settle(&tree, &control, &mut engine);
    {
        let mut t = tree.lock().unwrap();
        input.handle_pointer(&mut t, &control, PointerAction::Up, 210, 40, 1, WireModifiers::default());
    }
    for _ in 0..4 {
        settle(&tree, &control, &mut engine);
    }
    {
        let t = tree.lock().unwrap();
        assert!(
            !t.window_roots.contains(&recents_root2),
            "tapping empty backdrop in Recents must dismiss/close mobile-recents; roots={:?}, cmds={:?}",
            t.window_roots,
            t.window_commands
        );
    }
    assert!(
        wm_minimizes.lock().unwrap().is_empty(),
        "tapping empty backdrop in Recents must NOT minimize running apps; minimizes={:?}",
        wm_minimizes.lock().unwrap()
    );
}

#[test]
fn settings_wallpaper_click_preserves_scroll_offset_without_jumping() {
    use nsh_engine::HostChannel;
    use serde_json::json;

    let manifest_dir = std::path::PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    let entry = manifest_dir.join("../../apps/settings/App.tsx");
    let built = bundle_app_with_shared(&entry).expect("bundle apps/settings/App.tsx");

    let viewport = Size::new(Points(900.0), Points(680.0));
    let tree = Arc::new(Mutex::new(ViewTree::new(viewport)));
    let sink = TreeSink::new(tree.clone(), Arc::new(|| {}));
    let text_engine = EwokTextEngine::new(None);

    let broadcasts: Arc<Mutex<Vec<serde_json::Value>>> = Arc::new(Mutex::new(Vec::new()));
    let bcast_cl = broadcasts.clone();
    let host = HostChannel::new();
    host.handle("ewok.display.info", |call| {
        call.resolve(json!({ "width": 900, "height": 680, "scale": 2.0, "rotation": 0 }));
    });
    host.handle("ewok.gpu.info", |call| call.resolve(json!({ "g2d": false })));
    host.handle("ewok.session.info", |call| {
        call.resolve(json!({ "mode": "mobile", "shell": "/apps/desktop-mobile" }));
    });
    host.handle("ewok.fs.read", |call| call.resolve(json!({ "ok": false })));
    host.handle("ewok.fs.write", |call| call.resolve(json!({ "ok": true })));
    host.handle("ewok.window.selfId", |call| call.resolve(json!({ "winId": 10 })));
    host.handle("ewok.window.setBackdrop", |call| call.resolve(json!({ "ok": true })));
    host.handle("ewok.settings.broadcast", move |call| {
        bcast_cl.lock().unwrap().push(call.data().clone());
        call.resolve(json!({ "ok": true }));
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
    cfg.environment = ewokos_environment(900, 680, ColorScheme::Dark);
    cfg.header_heights = NO_NATIVE_HEADER;
    cfg.ui_sets = vec![nsh_base::registry()];
    cfg.cache = CacheOptions::off();
    cfg.host = host.clone();

    let mut engine = LocalEngine::start(cfg, text_engine.clone(), sink).expect("start settings");
    let control = engine.control();
    let root = {
        let t = tree.lock().unwrap();
        t.window_roots.iter().next().copied().unwrap_or(ROOT_ID)
    };
    control.set_root_size(root, viewport, EdgeInsets::default());
    for _ in 0..5 {
        settle(&tree, &control, &mut engine);
    }

    // Switch to Wallpaper section.
    let mut src_images = SourceImageCache::default();
    let mut img_table = ImageTable::new();
    let frame0 = {
        let t = tree.lock().unwrap();
        paint_root(&t, root, (900.0, 680.0), true, &text_engine, None, &mut src_images, &mut img_table)
    };
    let (wx, wy) = find_text_xy(&frame0, "Wallpaper").expect("Wallpaper sidebar item");
    let mut input = InputController::new();
    input.set_root(root);
    {
        let mut t = tree.lock().unwrap();
        input.handle_pointer(&mut t, &control, PointerAction::Down, wx + 8, wy + 6, 1, WireModifiers::default());
        input.handle_pointer(&mut t, &control, PointerAction::Up, wx + 8, wy + 6, 1, WireModifiers::default());
    }
    for _ in 0..5 {
        settle(&tree, &control, &mut engine);
    }

    // Scroll the vertical detail pane down by 240pt.
    let vscroll_id = {
        let t = tree.lock().unwrap();
        t.nodes
            .iter()
            .find_map(|(&id, n)| {
                if n.kind == nsh_core::ViewKind::Scroll
                    && !n.scroll.horizontal
                    && n.frame.size.width.0 > 300.0
                {
                    Some(id)
                } else {
                    None
                }
            })
            .expect("Settings detail pane must have a vertical <Scroll>")
    };
    {
        let mut t = tree.lock().unwrap();
        input.handle_wheel(&mut t, &control, 500, 300, 0, 240, WireModifiers::default());
    }
    for _ in 0..3 {
        settle(&tree, &control, &mut engine);
    }
    let y_before = {
        let t = tree.lock().unwrap();
        t.nodes.get(&vscroll_id).map(|n| n.scroll.offset.y.0).unwrap_or(0.0)
    };
    assert!(
        y_before >= 100.0,
        "expected vertical scroll offset >= 100 before click; got {y_before}"
    );

    // Click a scrolled-into-view Photo Wallpaper ("Endor Canopy") at y_before >= 100.
    let frame_scrolled = {
        let t = tree.lock().unwrap();
        paint_root(&t, root, (900.0, 680.0), true, &text_engine, None, &mut src_images, &mut img_table)
    };
    let (ax, ay) = find_text_xy(&frame_scrolled, "Endor Canopy")
        .unwrap_or_else(|| panic!("expected 'Endor Canopy' visible after scrolling; texts={:?}", all_texts(&frame_scrolled)));
    {
        let mut t = tree.lock().unwrap();
        input.handle_pointer(&mut t, &control, PointerAction::Down, ax + 10, ay, 1, WireModifiers::default());
        input.handle_pointer(&mut t, &control, PointerAction::Up, ax + 10, ay, 1, WireModifiers::default());
    }
    for _ in 0..5 {
        settle(&tree, &control, &mut engine);
    }

    let y_after = {
        let t = tree.lock().unwrap();
        t.nodes.get(&vscroll_id).map(|n| n.scroll.offset.y.0).unwrap_or(0.0)
    };
    assert!(
        (y_after - y_before).abs() < 1.0,
        "clicking a wallpaper must NOT jump scroll offset (before={y_before}, after={y_after})"
    );
    let bcasts = broadcasts.lock().unwrap();
    assert!(
        bcasts.iter().any(|b| {
            b.get("wallpaperPreset")
                .and_then(|v| v.as_str())
                .is_some_and(|id| id.starts_with("endor-"))
        }),
        "clicking Endor Canopy must broadcast wallpaperPreset='endor-*'; got {bcasts:?}"
    );
}

#[test]
fn settings_ar_hud_display_color_wraps_and_fits_iphone_portrait() {
    use nsh_engine::HostChannel;
    use serde_json::json;

    let manifest_dir = std::path::PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    let entry = manifest_dir.join("../../apps/settings/App.tsx");
    let built = bundle_app_with_shared(&entry).expect("bundle apps/settings/App.tsx");

    let viewport = Size::new(Points(420.0), Points(912.0));
    let tree = Arc::new(Mutex::new(ViewTree::new(viewport)));
    let sink = TreeSink::new(tree.clone(), Arc::new(|| {}));
    let text_engine = EwokTextEngine::new(None);

    let host = HostChannel::new();
    host.handle("ewok.display.info", |call| {
        call.resolve(json!({
            "width": 420,
            "height": 912,
            "physicalWidth": 1260,
            "physicalHeight": 2736,
            "scale": 3.0,
            "rotation": 0,
            "safe": { "x": 0, "y": 44, "width": 420, "height": 868 }
        }));
    });
    host.handle("ewok.gpu.info", |call| call.resolve(json!({ "g2d": false })));
    host.handle("ewok.session.info", |call| {
        call.resolve(json!({ "mode": "mobile", "shell": "/apps/desktop-mobile" }));
    });
    host.handle("ewok.fs.read", |call| {
        let p = call.data().get("path").and_then(|v| v.as_str()).unwrap_or("");
        if p.ends_with("settings.json") || p.ends_with("theme.json") {
            call.resolve(json!({
                "ok": true,
                "text": r##"{"theme":"ar-green","accent":"#00FF00","arTint":"#00FF00"}"##
            }));
        } else {
            call.resolve(json!({ "ok": false }));
        }
    });
    host.handle("ewok.fs.write", |call| call.resolve(json!({ "ok": true })));
    host.handle("ewok.window.selfId", |call| call.resolve(json!({ "winId": 10 })));
    host.handle("ewok.window.setBackdrop", |call| call.resolve(json!({ "ok": true })));
    host.handle("ewok.settings.broadcast", |call| call.resolve(json!({ "ok": true })));

    let mut caps = nsh_core::access::Capabilities::all();
    caps.host = vec!["ewok.*".into()];
    let policy = nsh_engine::Policy {
        harden: false,
        declared: Some(caps),
        granted: None,
    };

    let mut cfg = EngineConfig::new(App::Js(Bundle::source(built).with_policy(policy)));
    cfg.viewport = viewport;
    cfg.environment = ewokos_environment(420, 912, ColorScheme::Dark);
    cfg.header_heights = NO_NATIVE_HEADER;
    cfg.ui_sets = vec![nsh_base::registry()];
    cfg.cache = CacheOptions::off();
    cfg.host = host.clone();

    let mut engine = LocalEngine::start(cfg, text_engine.clone(), sink).expect("start settings");
    let control = engine.control();
    let root = {
        let t = tree.lock().unwrap();
        t.window_roots.iter().next().copied().unwrap_or(ROOT_ID)
    };
    control.set_root_size(root, viewport, EdgeInsets::default());
    for _ in 0..8 {
        settle(&tree, &control, &mut engine);
    }

    let mut src_images = SourceImageCache::default();
    let mut img_table = ImageTable::new();
    let frame0 = {
        let t = tree.lock().unwrap();
        paint_root(
            &t,
            root,
            (420.0, 912.0),
            true,
            &text_engine,
            None,
            &mut src_images,
            &mut img_table,
        )
    };
    // Compact iPhone Settings starts on the iOS grouped root list — tap "Appearance" to push-slide in.
    let (app_x, app_y) = find_text_xy(&frame0, "Appearance").expect("Appearance row in compact iOS Settings list");
    let mut input = InputController::new();
    input.set_root(root);
    {
        let mut t = tree.lock().unwrap();
        input.handle_pointer(&mut t, &control, PointerAction::Down, app_x + 12, app_y + 4, 1, WireModifiers::default());
        input.handle_pointer(&mut t, &control, PointerAction::Up, app_x + 12, app_y + 4, 1, WireModifiers::default());
    }
    for _ in 0..8 {
        std::thread::sleep(std::time::Duration::from_millis(40));
        settle(&tree, &control, &mut engine);
    }

    let frame_appearance = {
        let t = tree.lock().unwrap();
        paint_root(
            &t,
            root,
            (420.0, 912.0),
            true,
            &text_engine,
            None,
            &mut src_images,
            &mut img_table,
        )
    };
    let (ax, ay) = find_text_xy(&frame_appearance, "AR Pixel").expect("AR Pixel theme card");
    {
        let mut t = tree.lock().unwrap();
        input.handle_pointer(&mut t, &control, PointerAction::Down, ax + 6, ay, 1, WireModifiers::default());
        input.handle_pointer(&mut t, &control, PointerAction::Up, ax + 6, ay, 1, WireModifiers::default());
    }
    for _ in 0..8 {
        settle(&tree, &control, &mut engine);
    }

    let frame = {
        let t = tree.lock().unwrap();
        paint_root(
            &t,
            root,
            (420.0, 912.0),
            true,
            &text_engine,
            None,
            &mut src_images,
            &mut img_table,
        )
    };

    let texts = all_texts(&frame);
    assert!(
        texts.iter().any(|s| s.contains("AR HUD DISPLAY COLOR")),
        "expected AR HUD DISPLAY COLOR section; got texts={texts:?}"
    );
    let mut desc_lines = 0usize;
    let mut hex_desc_lines = 0usize;
    let mut seen_controls = std::collections::HashSet::new();
    for cmd in &frame.ops {
        if let DrawCmd::Text { x, w, text, .. } = cmd {
            if text.contains("monochrome AR") || text.contains("#00FF00).") {
                desc_lines += 1;
                assert!(
                    *x + *w <= 420 - 14,
                    "Optical Tint description line must stay within 420pt phone card: text={text:?}, x={x}, w={w}"
                );
            }
            if text.contains("#RRGGBB") || text.contains("press Apply") {
                hex_desc_lines += 1;
                assert!(
                    *x + *w <= 420 - 14,
                    "Custom Hex description line must stay within 420pt phone card: text={text:?}, x={x}, w={w}"
                );
            }
            if matches!(
                text.as_ref(),
                "Green" | "Amber" | "Cyan" | "Blue" | "Crimson" | "Violet" | "White" | "Apply" | "Reset"
            ) {
                seen_controls.insert(text.to_string());
                assert!(
                    *x + *w <= 420 - 14,
                    "Control label '{text}' must stay within 420pt phone card: x={x}, w={w}"
                );
            }
        }
    }
    assert!(desc_lines >= 2, "Optical Tint description should wrap to >= 2 lines on 420pt phone; got {desc_lines} (texts={texts:?})");
    assert!(hex_desc_lines >= 1, "Custom Hex description missing; texts={texts:?}");
    assert_eq!(seen_controls.len(), 9, "expected all 7 tint presets + Apply + Reset; got {seen_controls:?}");
}

#[test]
fn homescreen_uses_ios_horizontal_paging_and_dots_on_iphone_air_and_ipad_highres() {
    let manifest_dir = std::path::PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    let entry = manifest_dir.join("../../apps/desktop-mobile/App.tsx");
    let built = bundle_app_with_shared(&entry).expect("bundle apps/desktop-mobile/App.tsx");

    // 26 mock apps (6 pinned + 20 extra) so both iPhone Air (420x912) and
    // iPad high-res landscape (1376x1032) split cleanly across 2 horizontal pages.
    let mut mock_apps: Vec<serde_json::Value> = Vec::new();
    for i in 0..26 {
        mock_apps.push(serde_json::json!({
            "id": format!("org.ewokos.app{i}"),
            "shortId": format!("app{i}"),
            "name": format!("App {i}"),
            "role": "app",
            "path": format!("/apps/app{i}"),
            "icon": "hello",
            "category": "utilities",
            "formFactors": ["desktop", "tablet", "mobile"],
            "orientation": "any",
            "launchMode": "singleInstance",
            "dockOrder": 10 + i,
            "pinned": i < 6,
            "accent": "#3b82f6",
            "native": i >= 6
        }));
    }

    for (label, w, h) in [("iPhone Air", 420.0_f32, 912.0_f32), ("iPad HighRes", 1376.0_f32, 1032.0_f32)] {
        let viewport = Size::new(Points(w), Points(h));
        let tree = Arc::new(Mutex::new(ViewTree::new(viewport)));
        let sink = TreeSink::new(tree.clone(), Arc::new(|| {}));
        let text_engine = EwokTextEngine::new(None);

        let apps_clone = mock_apps.clone();
        let host = nsh_engine::HostChannel::new();
        host.handle("ewok.wm.subscribe", |call| {
            call.resolve(serde_json::json!({ "windows": [] }));
        });
        host.handle("ewok.wm.setPolicy", |call| {
            call.resolve(serde_json::json!({ "ok": true }));
        });
        host.handle("ewok.display.setInsets", |call| {
            call.resolve(serde_json::json!({ "ok": true }));
        });
        host.handle("ewok.apps.list", move |call| {
            call.resolve(serde_json::json!({ "apps": apps_clone }));
        });
        host.handle("ewok.fs.read", |call| {
            call.resolve(serde_json::json!({ "ok": false }));
        });
        host.handle("ewok.window.background", |call| {
            call.resolve(serde_json::Value::Null);
        });
        host.handle("ewok.window.setBackdrop", |call| {
            call.resolve(serde_json::json!({ "ok": true }));
        });

        let mut caps = nsh_core::access::Capabilities::all();
        caps.host = vec!["ewok.*".into()];
        let policy = nsh_engine::Policy {
            harden: false,
            declared: Some(caps),
            granted: None,
        };

        let mut cfg = EngineConfig::new(App::Js(Bundle::source(built.clone()).with_policy(policy)));
        cfg.viewport = viewport;
        cfg.environment = ewokos_environment(w as u32, h as u32, ColorScheme::Dark);
        cfg.header_heights = NO_NATIVE_HEADER;
        cfg.ui_sets = vec![nsh_base::registry()];
        cfg.cache = CacheOptions::off();
        cfg.host = host.clone();

        let mut engine = LocalEngine::start(cfg, text_engine.clone(), sink).expect("start shell");
        let control = engine.control();
        settle(&tree, &control, &mut engine);

        let _ = host.send(
            "ewok.connected",
            serde_json::json!({
                "display": {
                    "width": w as u32,
                    "height": h as u32,
                    "shape": "rect",
                    "radius": 0,
                    "safe": { "x": 0, "y": 0, "width": w as u32, "height": h as u32 }
                }
            }),
        );
        for _ in 0..10 {
            settle(&tree, &control, &mut engine);
        }

        // Verify HomeScreen has NO ScrollView, renders a full-width edge-to-edge
        // pager viewport (no mid-screen clip on iPad/iPhone), and shows the iOS page dots pill.
        let (has_scroll, pager_width, has_page_1_of_2, has_dot2) = {
            let t = tree.lock().unwrap();
            let mut found_scroll = false;
            let mut pager_w: f32 = 0.0;
            let mut found_pill = false;
            let mut found_dot2 = false;
            for n in t.nodes.values() {
                if n.kind == nsh_core::ViewKind::Scroll {
                    found_scroll = true;
                }
                if let Some(lbl) = n.props.accessibility.label.as_deref() {
                    if lbl == "Home Screen Pages" {
                        pager_w = n.frame.size.width.0;
                    }
                    if lbl == "Page 1 of 2" {
                        found_pill = true;
                    }
                    if lbl == "Go to page 2" {
                        found_dot2 = true;
                    }
                }
            }
            (found_scroll, pager_w, found_pill, found_dot2)
        };

        assert!(
            !has_scroll,
            "{label}: HomeScreen must not use ScrollView / scrollbars"
        );
        assert!(
            (pager_width - w).abs() < 1.0,
            "{label}: Home Screen Pages viewport width ({pager_width}) should match full screen width ({w}) to avoid mid-screen swipe clipping"
        );
        assert!(
            has_page_1_of_2,
            "{label}: expected iOS page indicator pill 'Page 1 of 2'"
        );
        assert!(has_dot2, "{label}: expected interactive 'Go to page 2' dot");
    }
}

#[cfg(feature = "term")]
#[test]
fn terminal_app_mounts_spawns_writes_reads_and_routes_keys() {
    use serde_json::json;

    let app_dir = std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("../../apps/terminal");
    let app_entry = app_dir.join("App.tsx");
    assert!(app_entry.is_file(), "apps/terminal/App.tsx must exist");

    let built = bundle_app_with_shared(&app_entry)
        .expect("bundle apps/terminal/App.tsx");

    let viewport = Size {
        width: Points(860.0),
        height: Points(540.0),
    };
    let text_engine = EwokTextEngine::default();
    let tree = Arc::new(Mutex::new(ViewTree::new(viewport)));
    let sink = TreeSink::new(tree.clone(), Arc::new(|| {}));
    let host = nsh_engine::HostChannel::new();

    let spawned: Arc<Mutex<Vec<serde_json::Value>>> = Arc::new(Mutex::new(Vec::new()));
    let written: Arc<Mutex<Vec<String>>> = Arc::new(Mutex::new(Vec::new()));
    let resized: Arc<Mutex<Vec<(u64, u64)>>> = Arc::new(Mutex::new(Vec::new()));
    let closed: Arc<Mutex<Vec<i64>>> = Arc::new(Mutex::new(Vec::new()));

    let spawned_cl = spawned.clone();
    host.handle("ewok.term.spawn", move |call| {
        let sid = {
            let mut sp = spawned_cl.lock().unwrap();
            sp.push(call.data().clone());
            sp.len() as i64
        };
        let cols = call.data().get("cols").and_then(|v| v.as_u64()).unwrap_or(80);
        let rows = call.data().get("rows").and_then(|v| v.as_u64()).unwrap_or(24);
        call.resolve(json!({
            "ok": true,
            "sid": sid,
            "pid": 40 + sid,
            "dev": "/dev/term99",
            "cols": cols,
            "rows": rows
        }));
    });
    let written_cl = written.clone();
    host.handle("ewok.term.write", move |call| {
        if let Some(s) = call.data().get("data").and_then(|v| v.as_str()) {
            written_cl.lock().unwrap().push(s.to_string());
        }
        call.resolve(json!({ "ok": true, "written": 1 }));
    });
    let resized_cl = resized.clone();
    host.handle("ewok.term.resize", move |call| {
        let cols = call.data().get("cols").and_then(|v| v.as_u64()).unwrap_or(0);
        let rows = call.data().get("rows").and_then(|v| v.as_u64()).unwrap_or(0);
        resized_cl.lock().unwrap().push((cols, rows));
        call.resolve(json!({ "ok": true }));
    });
    let closed_cl = closed.clone();
    host.handle("ewok.term.close", move |call| {
        if let Some(sid) = call.data().get("sid").and_then(|v| v.as_i64()) {
            closed_cl.lock().unwrap().push(sid);
        }
        call.resolve(json!({ "ok": true }));
    });
    host.handle("ewok.fs.read", |call| call.resolve(json!({ "ok": false })));
    host.handle("ewok.window.setBackdrop", |call| call.resolve(json!({ "ok": true })));
    host.handle("ewok.lifecycle.setKeepAlive", |call| call.resolve(json!({ "ok": true })));

    let mut caps = nsh_core::access::Capabilities::all();
    caps.host = vec!["ewok.*".into()];
    let policy = nsh_engine::Policy {
        harden: false,
        declared: Some(caps),
        granted: None,
    };

    let mut cfg = EngineConfig::new(App::Js(Bundle::source(built).with_policy(policy)));
    cfg.viewport = viewport;
    cfg.environment = ewokos_environment(920, 600, ColorScheme::Dark);
    cfg.header_heights = NO_NATIVE_HEADER;
    cfg.ui_sets = vec![nsh_base::registry()];
    cfg.cache = CacheOptions::off();
    cfg.host = host.clone();

    let mut engine = LocalEngine::start(cfg, text_engine.clone(), sink).expect("start terminal");
    let control = engine.control();

    let pump_with_actions = |tree: &Arc<Mutex<ViewTree>>,
                             control: &EngineControl,
                             engine: &mut LocalEngine<EwokTextEngine>| {
        for _ in 0..8 {
            engine.pump();
            let mut t = tree.lock().unwrap();
            let pending_roots = !t.pending_root_sizes.is_empty();
            t.sync_root_sizes(control);
            let pending_actions = t.drain_pending_actions(control);
            drop(t);
            if !pending_roots && !pending_actions {
                break;
            }
        }
    };

    pump_with_actions(&tree, &control, &mut engine);

    // Find the `<Window id="main">` root and report its size so `<Terminal>` lays out.
    let win_root = {
        let mut t = tree.lock().unwrap();
        let root = t.window_roots.iter().copied().next().unwrap_or(ROOT_ID);
        if root != ROOT_ID {
            control.set_root_size(root, viewport, EdgeInsets::default());
            if let Some(n) = t.nodes.get_mut(&root) {
                n.frame.size = viewport;
            }
        }
        root
    };
    pump_with_actions(&tree, &control, &mut engine);

    // Allow `<Terminal>`'s 80ms resize settle timer (or 180ms fallback) to fire and trigger `ewok.term.spawn`.
    for _ in 0..8 {
        std::thread::sleep(std::time::Duration::from_millis(35));
        pump_with_actions(&tree, &control, &mut engine);
        if !spawned.lock().unwrap().is_empty() {
            break;
        }
    }

    assert!(
        !spawned.lock().unwrap().is_empty(),
        "Terminal app must call ewok.term.spawn after layout"
    );

    // Push realistic `/bin/shell` prompt & ANSI output via `ewok.term.data`,
    // verifying EwokOS's raw `[/dev/term42]:/apps$` prompt is rewritten to
    // standard Apple macOS Terminal style (`ewok@EwokOS apps % `).
    let _ = host.send(
        "ewok.term.data",
        json!({ "sid": 1, "data": "\x1b[4m[/dev/term42]:/$\x1b[0m ls\r\nbin  etc  apps\r\n\x1b[4m[/dev/term42]:/apps$\x1b[0m " }),
    );
    pump_with_actions(&tree, &control, &mut engine);

    // Paint and verify the Apple-style prompt and shell output render as draw commands!
    let mut src_cache = SourceImageCache::default();
    let mut images = ImageTable::new();
    let frame = {
        let t = tree.lock().unwrap();
        paint_root(
            &t,
            win_root,
            (860.0, 540.0),
            false,
            &text_engine,
            None,
            &mut src_cache,
            &mut images,
        )
    };
    let joined = all_texts(&frame).join(" ");
    assert!(
        joined.contains("ewok@EwokOS / %")
            && joined.contains("ewok@EwokOS apps %")
            && joined.contains("bin"),
        "expected Apple-style terminal prompt & shell output to paint, got texts: {joined:?}"
    );
    assert!(
        !joined.contains("[/dev/term42]"),
        "raw EwokOS prompt should be rewritten to Apple style, got: {joined:?}"
    );
    // Verify top prompt sits naturally near the top of the viewport (30px tab bar + 4px pad),
    // with zero extra ListAlignment::Bottom slack pushing it downward.
    let first_prompt_y = frame
        .ops
        .iter()
        .find_map(|op| match op {
            nsh_platform_ewokos::DrawCmd::Text { y, text, .. }
                if text.contains("ewok@EwokOS") =>
            {
                Some(*y)
            }
            _ => None,
        })
        .expect("Apple prompt text op should be painted");
    assert!(
        first_prompt_y <= 46,
        "first terminal prompt should sit tight below the 30px tab bar (<= 46px), got y={first_prompt_y}"
    );

    // Verify no scrollbar thumb is painted at rest (macOS overlay scrollbar hidden by default).
    let has_scrollbar = frame.ops.iter().any(|op| match op {
        nsh_platform_ewokos::DrawCmd::Rect { x, w, fill, .. } => {
            *w == 4 && *x >= 840 && (*fill & 0x00FF_FFFF) == 0x0094_A3B8
        }
        _ => false,
    });
    assert!(
        !has_scrollbar,
        "overlay scrollbar must remain hidden by default at rest"
    );

    // Verify resizing / maximizing the terminal keeps the top prompt anchored
    // at the top IMMEDIATELY (even before the 80ms RESIZE_SETTLE timer fires),
    // preventing the bottom-aligned row list from dropping text downward.
    control.set_root_size(win_root, Size::new(Points(1376.0), Points(972.0)), EdgeInsets::default());
    pump_with_actions(&tree, &control, &mut engine);
    let max_frame = {
        let t = tree.lock().unwrap();
        paint_root(
            &t,
            win_root,
            (1376.0, 972.0),
            false,
            &text_engine,
            None,
            &mut src_cache,
            &mut images,
        )
    };
    let max_prompt_y = max_frame
        .ops
        .iter()
        .find_map(|op| match op {
            nsh_platform_ewokos::DrawCmd::Text { y, text, .. }
                if text.contains("ewok@EwokOS") =>
            {
                Some(*y)
            }
            _ => None,
        })
        .expect("Apple prompt text op should remain painted immediately on maximize");
    assert!(
        max_prompt_y <= 46,
        "maximized terminal prompt must stay anchored at top before RESIZE_SETTLE (<= 46px), got y={max_prompt_y}"
    );
    // And restoring back to normal size must also keep the top prompt visible
    // at the top rather than blanking out during RESIZE_SETTLE.
    control.set_root_size(win_root, Size::new(Points(860.0), Points(540.0)), EdgeInsets::default());
    pump_with_actions(&tree, &control, &mut engine);
    let restore_frame = {
        let t = tree.lock().unwrap();
        paint_root(
            &t,
            win_root,
            (860.0, 540.0),
            false,
            &text_engine,
            None,
            &mut src_cache,
            &mut images,
        )
    };
    let restore_prompt_y = restore_frame
        .ops
        .iter()
        .find_map(|op| match op {
            nsh_platform_ewokos::DrawCmd::Text { y, text, .. }
                if text.contains("ewok@EwokOS") =>
            {
                Some(*y)
            }
            _ => None,
        })
        .expect("Apple prompt text op should remain visible immediately on restore");
    assert!(
        restore_prompt_y <= 46,
        "restored terminal prompt must stay anchored at top before RESIZE_SETTLE (<= 46px), got y={restore_prompt_y}"
    );

    // Terminal intentionally stays unfocused on initial launch so opening it
    // never pops up the virtual keyboard; click the viewport first to focus it.
    let mut input = InputController::new();
    input.set_root(win_root);
    {
        let mut t = tree.lock().unwrap();
        input.handle_pointer(&mut t, &control, PointerAction::Down, 200, 120, 1, WireModifiers::default());
        input.handle_pointer(&mut t, &control, PointerAction::Up, 200, 120, 1, WireModifiers::default());
    }
    pump_with_actions(&tree, &control, &mut engine);

    // Now test keyboard input routing mirroring `deskd`'s exact split stream:
    // KEY_PRESS (text = None) + TEXT_INPUT (code = "", text = Some(ch)) for printable chars,
    // plus special keys (Backspace, Enter, ArrowUp, Ctrl+C).
    let mut send_event = |input: &mut InputController,
                          code: &str,
                          text: Option<&str>,
                          mods: WireModifiers| {
        {
            let mut t = tree.lock().unwrap();
            input.handle_key(&mut t, &control, KeyAction::Down, code, None, mods);
            if let Some(ch) = text {
                input.handle_key(&mut t, &control, KeyAction::Down, "", Some(ch), WireModifiers(0));
            }
            input.handle_key(&mut t, &control, KeyAction::Up, code, None, mods);
        }
        pump_with_actions(&tree, &control, &mut engine);
    };

    send_event(&mut input, "p", Some("p"), WireModifiers(0));
    send_event(&mut input, "w", Some("w"), WireModifiers(0));
    send_event(&mut input, "d", Some("d"), WireModifiers(0));
    send_event(&mut input, "Backspace", None, WireModifiers(0));
    send_event(&mut input, "d", Some("d"), WireModifiers(0));
    send_event(&mut input, "Enter", None, WireModifiers(0));
    send_event(&mut input, "ArrowUp", None, WireModifiers(0));
    // Ctrl+C (MOD_CTRL = 1 << 1 = 0x02 in EwokOS WireModifiers)
    send_event(&mut input, "c", None, WireModifiers(0x02));

    let payload = written.lock().unwrap().concat();
    assert_eq!(
        payload, "pwd\x7fd\r\x1b[A\x03",
        "expected exact VT key sequence with zero duplicate chars, got: {payload:?}"
    );

    // Multi-tab history preservation regression test:
    // Click '+' to open Tab 2, send output to Tab 2, then click Tab 1 ('apps')
    // and verify Tab 1's previous history is still 100% visible!
    let click_label = |input: &mut InputController,
                       frame: &nsh_platform_ewokos::PaintedFrame,
                       label: &str,
                       engine: &mut LocalEngine<EwokTextEngine>| {
        let (cx, cy) = frame
            .ops
            .iter()
            .find_map(|op| match op {
                nsh_platform_ewokos::DrawCmd::Text { x, y, w, h, text, .. }
                    if text.trim() == label =>
                {
                    Some((*x + *w / 2, *y + *h / 2))
                }
                _ => None,
            })
            .unwrap_or_else(|| panic!("expected clickable label '{label}' in frame"));
        {
            let mut t = tree.lock().unwrap();
            input.handle_pointer(
                &mut t,
                &control,
                PointerAction::Down,
                cx,
                cy,
                0,
                WireModifiers(0),
            );
            input.handle_pointer(
                &mut t,
                &control,
                PointerAction::Up,
                cx,
                cy,
                0,
                WireModifiers(0),
            );
        }
        pump_with_actions(&tree, &control, engine);
    };

    click_label(&mut input, &frame, "+", &mut engine);
    for _ in 0..8 {
        std::thread::sleep(std::time::Duration::from_millis(35));
        pump_with_actions(&tree, &control, &mut engine);
        if spawned.lock().unwrap().len() >= 2 {
            break;
        }
    }
    assert!(
        spawned.lock().unwrap().len() >= 2,
        "clicking '+' must spawn a second independent terminal session"
    );
    let _ = host.send(
        "ewok.term.data",
        json!({ "sid": 2, "data": "\x1b[4m[/dev/term42]:/dev$\x1b[0m TAB2_MARKER\r\n" }),
    );
    pump_with_actions(&tree, &control, &mut engine);

    let frame_tab2 = {
        let t = tree.lock().unwrap();
        paint_root(
            &t,
            win_root,
            (860.0, 540.0),
            false,
            &text_engine,
            None,
            &mut src_cache,
            &mut images,
        )
    };
    let tab2_text = all_texts(&frame_tab2).join(" ");
    assert!(
        tab2_text.contains("TAB2_MARKER"),
        "Tab 2 should display its own output, got: {tab2_text:?}"
    );

    // Now switch BACK to Tab 1 (whose title updated to '/apps — shell') and verify its
    // full original session output is still rendered intact!
    click_label(&mut input, &frame_tab2, "/apps — shell", &mut engine);
    let frame_back_tab1 = {
        let t = tree.lock().unwrap();
        paint_root(
            &t,
            win_root,
            (860.0, 540.0),
            false,
            &text_engine,
            None,
            &mut src_cache,
            &mut images,
        )
    };
    let back_tab1_text = all_texts(&frame_back_tab1).join(" ");
    assert!(
        back_tab1_text.contains("ewok@EwokOS apps %") && back_tab1_text.contains("bin"),
        "switching back to history Tab 1 must preserve its entire screen buffer, got: {back_tab1_text:?}"
    );

    // Regression test for EwokOS `/bin/clear`: it writes bare `\x1b[2J` without
    // `\x1b[H`. After several lines of output + `\x1b[2J` + new prompt, the
    // prompt must sit at the very top row (same y as row 0), NOT stay at the old row!
    let top_row_y = frame_back_tab1
        .ops
        .iter()
        .filter_map(|op| match op {
            nsh_platform_ewokos::DrawCmd::Text { y, text, .. }
                if text.contains("ewok@EwokOS") =>
            {
                Some(*y)
            }
            _ => None,
        })
        .min()
        .expect("expected initial prompt row y on Tab 1");

    let _ = host.send(
        "ewok.term.data",
        json!({
            "sid": 1,
            "data": "l1\r\nl2\r\nl3\r\nl4\r\nl5\r\nl6\r\nl7\r\nl8\r\n\x1b[2J\x1b[4m[/dev/term41]:/$\x1b[0m "
        }),
    );
    pump_with_actions(&tree, &control, &mut engine);

    let frame_after_clear = {
        let t = tree.lock().unwrap();
        paint_root(
            &t,
            win_root,
            (860.0, 540.0),
            false,
            &text_engine,
            None,
            &mut src_cache,
            &mut images,
        )
    };
    let cleared_text = all_texts(&frame_after_clear).join(" ");
    assert!(
        !cleared_text.contains("l1") && !cleared_text.contains("l8"),
        "bare CSI 2J from /bin/clear must erase previous screen lines, got: {cleared_text:?}"
    );
    let cleared_prompt_y = frame_after_clear
        .ops
        .iter()
        .filter_map(|op| match op {
            nsh_platform_ewokos::DrawCmd::Text { y, text, .. }
                if text.contains("ewok@EwokOS / %") =>
            {
                Some(*y)
            }
            _ => None,
        })
        .min()
        .expect("expected prompt 'ewok@EwokOS / %' after clear");
    assert!(
        (cleared_prompt_y - top_row_y).abs() <= 2,
        "after /bin/clear (\\x1b[2J), prompt must return to top row (y={top_row_y}), got y={cleared_prompt_y}"
    );
}

#[test]
fn virtual_keyboard_control_center_toggle_topmost_and_adaptive_layouts() {
    use nsh_core::desktop::DesktopCommand;
    use nsh_engine::HostChannel;
    use serde_json::json;

    let manifest_dir = std::path::PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    let entry = manifest_dir.join("../../apps/desktop/App.tsx");
    let built_desk = bundle_app_with_shared(&entry).expect("bundle apps/desktop/App.tsx");

    let text_engine = EwokTextEngine::new(None);
    let viewport = Size::new(Points(1280.0), Points(800.0));
    let tree = Arc::new(Mutex::new(ViewTree::new(viewport)));
    let sink = TreeSink::new(tree.clone(), Arc::new(|| {}));

    let injected_keys: Arc<Mutex<Vec<serde_json::Value>>> = Arc::new(Mutex::new(Vec::new()));
    let injected_texts: Arc<Mutex<Vec<String>>> = Arc::new(Mutex::new(Vec::new()));
    let kb_insets: Arc<Mutex<Vec<f64>>> = Arc::new(Mutex::new(Vec::new()));

    let host = HostChannel::new();
    let keys_cl = injected_keys.clone();
    host.handle("ewok.input.key", move |call| {
        keys_cl.lock().unwrap().push(call.data().clone());
        call.resolve(json!({ "ok": true, "rc": 0 }));
    });
    let texts_cl = injected_texts.clone();
    host.handle("ewok.input.text", move |call| {
        if let Some(s) = call.data().get("text").and_then(|v| v.as_str()) {
            texts_cl.lock().unwrap().push(s.to_string());
        }
        call.resolve(json!({ "ok": true, "rc": 0 }));
    });
    let insets_cl = kb_insets.clone();
    host.handle("ewok.display.setInsets", move |call| {
        if let Some(kh) = call.data().get("keyboardHeight").and_then(|v| v.as_f64()) {
            insets_cl.lock().unwrap().push(kh);
        }
        call.resolve(json!({ "ok": true }));
    });
    host.handle("ewok.display.info", |call| {
        call.resolve(json!({
            "width": 1280, "height": 800, "scale": 2.0, "shape": "rect", "radius": 0,
            "safe": { "x": 0, "y": 0, "width": 1280, "height": 800 }
        }));
    });
    host.handle("ewok.wm.setPolicy", |call| call.resolve(json!({ "ok": true })));
    host.handle("ewok.wm.subscribe", |call| call.resolve(json!({ "windows": [] })));
    host.handle("ewok.apps.list", |call| call.resolve(json!({ "ok": true, "apps": [] })));
    host.handle("ewok.gpu.info", |call| call.resolve(json!({ "fps": 60 })));
    host.handle("ewok.fs.read", |call| call.resolve(json!({ "ok": false })));
    host.handle("ewok.window.background", |call| call.resolve(serde_json::Value::Null));
    host.handle("ewok.window.setBackdrop", |call| call.resolve(json!({ "ok": true })));
    host.handle("ewok.window.setTransform", |call| call.resolve(json!({ "ok": true })));
    host.handle("ewok.window.startMove", |call| call.resolve(json!({ "ok": true })));
    host.handle("ewok.settings.broadcast", |call| call.resolve(json!({ "ok": true })));

    let manifest_raw = std::fs::read_to_string(manifest_dir.join("../../apps/desktop/nsh.json"))
        .expect("read apps/desktop/nsh.json");
    let manifest_json: serde_json::Value =
        serde_json::from_str(&manifest_raw).expect("parse apps/desktop/nsh.json");
    let (caps, dropped) = nsh_core::access::Capabilities::from_json_lenient(
        manifest_json.get("capabilities").expect("capabilities block"),
    )
    .expect("parse desktop capabilities");
    assert!(dropped.is_empty(), "desktop capabilities must have no dropped keys: {dropped:?}");
    let policy = nsh_engine::Policy {
        harden: false,
        declared: Some(caps),
        granted: None,
    };
    let mut cfg = EngineConfig::new(App::Js(Bundle::source(built_desk).with_policy(policy)));
    cfg.viewport = viewport;
    cfg.environment = ewokos_environment(1280, 800, ColorScheme::Dark);
    cfg.header_heights = NO_NATIVE_HEADER;
    cfg.ui_sets = vec![nsh_base::registry()];
    cfg.cache = CacheOptions::off();
    cfg.host = host.clone();

    let mut engine = LocalEngine::start(cfg, text_engine.clone(), sink)
        .expect("start desktop shell for virtual keyboard test");
    let control = engine.control();
    let _ = host.send(
        "ewok.connected",
        json!({
            "display": {
                "width": 1280, "height": 800, "scale": 2.0, "shape": "rect", "radius": 0,
                "safe": { "x": 0, "y": 0, "width": 1280, "height": 800 }
            }
        }),
    );
    for _ in 0..8 {
        settle(&tree, &control, &mut engine);
    }

    let mut win_roots: std::collections::HashMap<String, (nsh_core::NodeId, Size<Points>)> =
        std::collections::HashMap::new();
    let mut kb_surface_spec: Option<serde_json::Value> = None;
    let drain_win_cmds = |tree: &Arc<Mutex<ViewTree>>,
                          control: &nsh_engine::EngineControl,
                          engine: &mut LocalEngine<EwokTextEngine>,
                          win_roots: &mut std::collections::HashMap<String, (nsh_core::NodeId, Size<Points>)>,
                          kb_surface_spec: &mut Option<serde_json::Value>| {
        let mut opened = Vec::new();
        {
            let mut t = tree.lock().unwrap();
            for (root, cmd) in std::mem::take(&mut t.window_commands) {
                if let DesktopCommand::OpenWindow(o) = cmd {
                    let id = o.options.id.clone();
                    let sz = o
                        .options
                        .default_size
                        .unwrap_or(Size::new(Points(1280.0), Points(32.0)));
                    if id == "virtual-keyboard" {
                        let surf = nsh_platform_ewokos::windows::Surface::open(
                            99,
                            root,
                            &o,
                            Some((1280, 800)),
                            (sz.width.0.round() as u32, sz.height.0.round() as u32),
                        );
                        *kb_surface_spec = Some(surf.spec());
                    }
                    win_roots.insert(id, (root, sz));
                    opened.push((root, sz));
                }
            }
        }
        for (root, sz) in opened {
            control.set_root_size(root, sz, EdgeInsets::default());
        }
        for _ in 0..4 {
            settle(tree, control, engine);
        }
    };
    drain_win_cmds(&tree, &control, &mut engine, &mut win_roots, &mut kb_surface_spec);

    let find_a11y_center = |tree: &Arc<Mutex<ViewTree>>,
                            root: nsh_core::NodeId,
                            needle: &str|
     -> Option<(i32, i32)> {
        let t = tree.lock().unwrap();
        fn walk(
            t: &ViewTree,
            id: nsh_core::NodeId,
            ox: f32,
            oy: f32,
            needle: &str,
        ) -> Option<(i32, i32)> {
            let node = t.nodes.get(&id)?;
            let fx = ox + node.frame.origin.x.0;
            let fy = oy + node.frame.origin.y.0;
            if node
                .props
                .accessibility
                .label
                .as_deref()
                .is_some_and(|l| l == needle || (needle.len() > 5 && l.contains(needle)))
                && node.frame.size.width.0 > 1.0
                && node.frame.size.height.0 > 1.0
            {
                let cx = (fx + node.frame.size.width.0 * 0.5).round() as i32;
                let cy = (fy + node.frame.size.height.0 * 0.5).round() as i32;
                return Some((cx, cy));
            }
            for &child in &node.children {
                if let Some(hit) = walk(t, child, fx, fy, needle) {
                    return Some(hit);
                }
            }
            None
        }
        walk(&t, root, 0.0, 0.0, needle)
    };

    let click_accessible = |root: nsh_core::NodeId,
                            needle: &str,
                            engine: &mut LocalEngine<EwokTextEngine>| {
        let (cx, cy) = find_a11y_center(&tree, root, needle)
            .unwrap_or_else(|| panic!("expected accessible node '{needle}' under root {root:?}"));
        let mut input = InputController::new();
        input.set_root(root);
        {
            let mut t = tree.lock().unwrap();
            input.handle_pointer(
                &mut t,
                &control,
                PointerAction::Down,
                cx,
                cy,
                1,
                WireModifiers::default(),
            );
            input.handle_pointer(
                &mut t,
                &control,
                PointerAction::Up,
                cx,
                cy,
                1,
                WireModifiers::default(),
            );
        }
        for _ in 0..4 {
            settle(&tree, &control, engine);
        }
    };

    // 1. Click Control Center glyph in MenuBar -> opens control-center popup
    let (menubar_root, _) = *win_roots.get("menubar").expect("menubar window root");
    click_accessible(menubar_root, "Control Center", &mut engine);
    drain_win_cmds(&tree, &control, &mut engine, &mut win_roots, &mut kb_surface_spec);
    let (cc_root, _) = *win_roots.get("control-center").expect("control-center window root");

    // 2. Click Virtual Keyboard toggle inside Control Center -> opens virtual-keyboard on highest layer!
    click_accessible(cc_root, "Virtual Keyboard", &mut engine);
    drain_win_cmds(&tree, &control, &mut engine, &mut win_roots, &mut kb_surface_spec);
    let (kb_root, _) = *win_roots
        .get("virtual-keyboard")
        .expect("virtual-keyboard window root must open");

    let spec = kb_surface_spec
        .as_ref()
        .expect("virtual-keyboard surface spec must be captured");
    assert_eq!(spec["role"], "overlay", "keyboard must use highest overlay layer (Layer 5)");
    assert_eq!(spec["input"], true, "keyboard overlay must accept pointer/touch input");
    assert_eq!(spec["focusable"], false, "keyboard must NEVER steal keyboard focus");

    // Verify widescreen 1280x800 uses ipados-wide 5-row layout (number row + Tab + Float toggle)
    assert!(
        find_a11y_center(&tree, kb_root, "Key `").is_some()
            && find_a11y_center(&tree, kb_root, "Key Tab").is_some()
            && find_a11y_center(&tree, kb_root, "Float Keyboard").is_some(),
        "1280px display must render 5-row ipados-wide layout with number row, Tab, and Float toggle"
    );

    // 3. Tap 'a', Shift + 'b' (one-shot uppercase), Ctrl + 'c' (shortcut), and Emoji
    click_accessible(kb_root, "Key a", &mut engine);
    click_accessible(kb_root, "Key Shift", &mut engine);
    click_accessible(kb_root, "Key b", &mut engine);
    click_accessible(kb_root, "Key Control", &mut engine);
    click_accessible(kb_root, "Key c", &mut engine);
    click_accessible(kb_root, "Key Emoji", &mut engine);
    click_accessible(kb_root, "Emoji 😀", &mut engine);
    click_accessible(kb_root, "Back to ABC", &mut engine);

    {
        let keys = injected_keys.lock().unwrap();
        assert!(
            keys.iter().any(|k| k["keycode"] == 0x04 && k["ascii"] == ('a' as u32)),
            "tapping 'a' must inject HID_A + ascii 'a'; got {keys:?}"
        );
        assert!(
            keys.iter().any(|k| k["keycode"] == 0x05 && k["ascii"] == ('B' as u32)),
            "Shift + 'b' must inject HID_B + uppercase 'B'; got {keys:?}"
        );
        assert!(
            keys.iter()
                .any(|k| k["keycode"] == 0x06 && k["modifiers"] == 2 && k["ascii"] == 0),
            "Ctrl + 'c' must inject HID_C with MOD_CTRL and ascii=0; got {keys:?}"
        );
    }
    {
        let texts = injected_texts.lock().unwrap();
        assert!(
            texts.iter().any(|s| s == "😀"),
            "Emoji tap must commit UTF-8 via ewok.input.text; got {texts:?}"
        );
    }

    // 3b. Toggle iPadOS Floating Mini Keyboard on widescreen -> drag handle appears & inset clears to 0
    click_accessible(kb_root, "Float Keyboard", &mut engine);
    control.set_root_size(kb_root, Size::new(Points(352.0), Points(282.0)), EdgeInsets::default());
    for _ in 0..4 {
        settle(&tree, &control, &mut engine);
    }
    assert!(
        find_a11y_center(&tree, kb_root, "Drag Floating Keyboard").is_some()
            && find_a11y_center(&tree, kb_root, "Key Numbers 123").is_some(),
        "Floating mode must render compact iPadOS mini keyboard with drag handle"
    );
    assert_eq!(
        kb_insets.lock().unwrap().last().copied(),
        Some(0.0),
        "Floating mini keyboard must not reserve full-width bottom inset"
    );

    // 4. Adaptive narrow iPhone portrait mode (390x844) -> switches cleanly to ios-compact!
    let _ = host.send(
        "ewok.connected",
        json!({
            "display": {
                "width": 390, "height": 844, "scale": 3.0, "shape": "rect", "radius": 0,
                "safe": { "x": 0, "y": 0, "width": 390, "height": 844 }
            }
        }),
    );
    control.set_root_size(kb_root, Size::new(Points(390.0), Points(292.0)), EdgeInsets::default());
    for _ in 0..5 {
        settle(&tree, &control, &mut engine);
    }
    assert!(
        find_a11y_center(&tree, kb_root, "Dismiss Keyboard").is_some()
            && find_a11y_center(&tree, kb_root, "Switch Emoji").is_some()
            && find_a11y_center(&tree, kb_root, "Key Numbers 123").is_some()
            && find_a11y_center(&tree, kb_root, "Key Tab").is_none()
            && find_a11y_center(&tree, kb_root, "Float Keyboard").is_none(),
        "390px iPhone portrait display must adapt to authentic 4-row ios-compact iOS keyboard with bottom chin"
    );

    // 4b. EwokOS iPhone Air Portrait preset (1260x2736 @2x -> 630x1368 pt) also uses ios-compact!
    let _ = host.send(
        "ewok.connected",
        json!({
            "display": {
                "width": 630, "height": 1368, "scale": 2.0, "shape": "rect", "radius": 0,
                "safe": { "x": 0, "y": 0, "width": 630, "height": 1368 }
            }
        }),
    );
    control.set_root_size(kb_root, Size::new(Points(630.0), Points(368.0)), EdgeInsets::default());
    for _ in 0..5 {
        settle(&tree, &control, &mut engine);
    }
    assert!(
        find_a11y_center(&tree, kb_root, "Dismiss Keyboard").is_some()
            && find_a11y_center(&tree, kb_root, "Key Tab").is_none()
            && find_a11y_center(&tree, kb_root, "Float Keyboard").is_none(),
        "630x1368 iPhone Air Portrait display must also select authentic ios-compact iOS keyboard"
    );

    // 5. Adaptive tablet portrait mode (768x1024) -> switches cleanly to ipados-regular!
    let _ = host.send(
        "ewok.connected",
        json!({
            "display": {
                "width": 768, "height": 1024, "scale": 2.0, "shape": "rect", "radius": 0,
                "safe": { "x": 0, "y": 0, "width": 768, "height": 1024 }
            }
        }),
    );
    control.set_root_size(kb_root, Size::new(Points(768.0), Points(278.0)), EdgeInsets::default());
    for _ in 0..5 {
        settle(&tree, &control, &mut engine);
    }
    assert!(
        find_a11y_center(&tree, kb_root, "Key Tab").is_some()
            && find_a11y_center(&tree, kb_root, "Float Keyboard").is_some()
            && find_a11y_center(&tree, kb_root, "Key `").is_none(),
        "768px tablet portrait display must adapt to 4-row ipados-regular keyboard (Tab + Float, no 5th number row)"
    );

    // 6. Dismiss closes keyboard and clears keyboard inset back to 0
    click_accessible(kb_root, "Close Keyboard", &mut engine);
    {
        let insets = kb_insets.lock().unwrap();
        assert!(
            insets.iter().any(|&h| h > 200.0) && insets.last().copied() == Some(0.0),
            "opening/closing keyboard must publish non-zero inset then reset to 0; got {insets:?}"
        );
    }
}
