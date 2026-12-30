//! Прослойка между страницей Toolster и ядрами jgenesis (GPL-3.0): Mega Drive, Master System, Game Gear.
//! Кнопки: A 1, B 2, C 4, Start 8, вправо 16, влево 32, вверх 64, вниз 128, X 256, Y 512, Z 1024, Mode 2048. У Master System 1 и 2 - это A и B.
#![allow(static_mut_refs, clippy::missing_safety_doc)]

use genesis_config::cheats::GenesisCheatCodeType;
use genesis_config::{GenesisButton as G, GenesisController, GenesisControllerType, GenesisEmulatorConfig, GenesisInputs};
use genesis_core::api::GenesisHardware;
use genesis_core::GenesisEmulator;
use jgenesis_common::cheats::ByteCheatCodeU16Address;
use jgenesis_common::frontend::*;
use jgenesis_common::input::Player;
use smsgg_config::cheats::SmsGgCheatCodeType;
use smsgg_config::{GgAspectRatio, SmsAspectRatio, SmsGgButton as S, SmsGgInputs, SmsModel};
use smsgg_core::{SmsGgEmulator, SmsGgEmulatorConfig, SmsGgHardware};
use std::convert::Infallible;
use std::num::NonZeroU32;

/// Случайное содержимое памяти при включении: браузерного источника здесь нет, хватает простого счётчика.
#[unsafe(no_mangle)]
unsafe extern "Rust" fn __getrandom_v03_custom(dest: *mut u8, len: usize) -> Result<(), getrandom::Error> {
    static mut S: u32 = 0x9E37_79B9;
    for i in 0..len { unsafe { S ^= S << 13; S ^= S >> 17; S ^= S << 5; dest.add(i).write(S as u8); } }
    Ok(())
}

const CORE_RATE: f64 = 48000.0;

enum Core {
    Md(Box<GenesisEmulator>, GenesisEmulatorConfig),
    Sms(Box<SmsGgEmulator>, SmsGgEmulatorConfig),
}

#[derive(Default)]
struct Screen { px: Vec<u8>, w: u32, h: u32, aspect: f64, fps: f64, skip: bool }
impl Renderer for Screen {
    type Err = Infallible;
    fn render_frame(&mut self, fb: &[Color], size: FrameSize, timing: FrameTiming, opt: RenderFrameOptions) -> Result<(), Infallible> {
        self.fps = timing.average_fps;
        if self.skip { return Ok(()); }
        (self.w, self.h) = (size.width, size.height);
        self.aspect = f64::from(size.width) / f64::from(size.height) * opt.pixel_aspect_ratio.map_or(1.0, f64::from);
        self.px.clear();
        for c in &fb[..(size.width * size.height) as usize] { self.px.extend_from_slice(&[c.r, c.g, c.b, 255]); }
        Ok(())
    }
}

#[derive(Default)]
struct Sound { q: Vec<(f64, f64)> }
impl AudioOutput for Sound {
    type Err = Infallible;
    fn push_sample(&mut self, l: f64, r: f64) -> Result<(), Infallible> { self.q.push((l, r)); Ok(()) }
}

#[derive(Default)]
struct Save { data: Vec<u8>, dirty: bool }
impl SaveWriter for Save {
    type Err = String;
    fn load_bytes(&mut self, ext: &str) -> Result<Vec<u8>, String> {
        if ext == "sav" && !self.data.is_empty() { Ok(self.data.clone()) } else { Err(String::new()) }
    }
    fn persist_bytes(&mut self, ext: &str, bytes: &[u8]) -> Result<(), String> {
        if ext == "sav" { self.data = bytes.to_vec(); self.dirty = true; }
        Ok(())
    }
    fn load_serialized<D: bincode::Decode<()>>(&mut self, _: &str) -> Result<D, String> { Err(String::new()) }
    fn persist_serialized<E: bincode::Encode>(&mut self, _: &str, _: E) -> Result<(), String> { Ok(()) }
}

/// Кубический пересчёт частоты; при ускорении игры - среднее по отрезку.
#[derive(Default)]
struct Resampler { h: [(f64, f64); 4], pos: f64, acc: (f64, f64), left: f64 }
impl Resampler {
    fn run(&mut self, input: &[(f64, f64)], step: f64, out: &mut Vec<i16>) {
        out.clear();
        let mut put = |l: f64, r: f64| { for v in [l, r] { out.push((v * 32767.0).clamp(-32768.0, 32767.0) as i16); } };
        for &s in input {
            if step > 1.5 {
                self.acc.0 += s.0; self.acc.1 += s.1; self.left += 1.0;
                if self.left >= step { put(self.acc.0 / self.left, self.acc.1 / self.left); self.acc = (0.0, 0.0); self.left = 0.0; }
                continue;
            }
            self.h = [self.h[1], self.h[2], self.h[3], s];
            while self.pos < 1.0 {
                let t = self.pos;
                let f = |a: f64, b: f64, d: f64, e: f64| b + 0.5 * t * (d - a + t * (2.0 * a - 5.0 * b + 4.0 * d - e + t * (3.0 * (b - d) + e - a)));
                let h = &self.h;
                put(f(h[0].0, h[1].0, h[2].0, h[3].0), f(h[0].1, h[1].1, h[2].1, h[3].1));
                self.pos += step;
            }
            self.pos -= 1.0;
        }
    }
}

struct App { core: Option<Core>, rom: Vec<u8>, kind: i32, screen: Screen, sound: Sound, save: Save, rs: Resampler, out: Vec<i16>, blob: Vec<u8> }
static mut APP: Option<App> = None;
fn app() -> &'static mut App {
    unsafe { APP.get_or_insert_with(|| App { core: None, rom: vec![], kind: 0, screen: Screen::default(), sound: Sound::default(), save: Save::default(), rs: Resampler::default(), out: vec![], blob: vec![] }) }
}
fn bin() -> impl bincode::config::Config { bincode::config::standard().with_little_endian().with_fixed_int_encoding() }

fn sms_config() -> SmsGgEmulatorConfig {
    SmsGgEmulatorConfig {
        sms_timing_mode: TimingMode::Ntsc, sms_model: SmsModel::default(), forced_psg_version: None, sms_aspect_ratio: SmsAspectRatio::default(), gg_aspect_ratio: GgAspectRatio::default(),
        forced_region: None, remove_sprite_limit: false, sms_crop_left_border: false, sms_crop_vertical_border: true, gg_frame_blending: false, gg_use_sms_resolution: false,
        psg_channels_enabled: [true; 4], fm_sound_unit_enabled: true, z80_divider: NonZeroU32::new(smsgg_core::NATIVE_Z80_DIVIDER).unwrap(), allow_opposing_joypad_directions: false, cheat_codes: vec![],
    }
}

impl App {
    fn start(&mut self) -> bool {
        self.rs = Resampler::default();
        let rom = self.rom.clone();
        self.core = Some(if self.kind == 0 {
            let cfg = GenesisEmulatorConfig::default();
            match GenesisEmulator::create(GenesisHardware::Standalone, Some(rom), None, None, cfg.clone(), &mut self.save) {
                Ok(mut e) => { e.update_audio_output_frequency(48000); Core::Md(Box::new(e), cfg) }
                Err(_) => return false,
            }
        } else {
            let cfg = sms_config();
            let hw = match self.kind { 2 => SmsGgHardware::GameGear, 3 => SmsGgHardware::Sg1000, _ => SmsGgHardware::MasterSystem };
            let mut e = SmsGgEmulator::create(Some(rom), None, hw, cfg.clone(), &mut self.save);
            e.update_audio_output_frequency(48000);
            Core::Sms(Box::new(e), cfg)
        });
        self.save.dirty = false;
        true
    }
}

fn md_pad(k: u32) -> GenesisController {
    let mut c = GenesisController::new(GenesisControllerType::SixButton);
    for (i, b) in [G::A, G::B, G::C, G::Start, G::Right, G::Left, G::Up, G::Down, G::X, G::Y, G::Z, G::Mode].into_iter().enumerate() { c.set_field(b, k >> i & 1 != 0); }
    c
}

#[unsafe(no_mangle)]
pub extern "C" fn emu_malloc(n: usize) -> *mut u8 { let mut v = Vec::<u8>::with_capacity(n.max(1)); let p = v.as_mut_ptr(); std::mem::forget(v); p }
#[unsafe(no_mangle)]
pub unsafe extern "C" fn emu_free(p: *mut u8, n: usize) { unsafe { drop(Vec::from_raw_parts(p, 0, n.max(1))) } }
/// 0 - Mega Drive, 1 - Master System, 2 - Game Gear, 3 - SG-1000
#[unsafe(no_mangle)]
pub extern "C" fn emu_kind(k: i32) { app().kind = k; }
#[unsafe(no_mangle)]
pub unsafe extern "C" fn emu_load(p: *const u8, n: usize, save: *const u8, sn: usize) -> i32 {
    let a = app();
    a.core = None;
    a.rom = unsafe { std::slice::from_raw_parts(p, n) }.to_vec();
    a.save.data = if sn > 0 { unsafe { std::slice::from_raw_parts(save, sn) }.to_vec() } else { vec![] };
    if a.start() { a.kind } else { -1 }
}
#[unsafe(no_mangle)]
pub extern "C" fn emu_unload() { app().core = None; }
#[unsafe(no_mangle)]
pub extern "C" fn emu_reset() { match &mut app().core { Some(Core::Md(e, _)) => e.soft_reset(), Some(Core::Sms(e, _)) => { let a = app(); e.hard_reset(&mut a.save) } None => {} } }
#[unsafe(no_mangle)]
pub extern "C" fn emu_frame(k1: u32, k2: u32, out_rate: f64, speed: f64, draw: i32) -> i32 {
    let a = app();
    a.sound.q.clear();
    a.screen.skip = draw == 0;
    match &mut a.core {
        Some(Core::Md(e, _)) => {
            let inputs = GenesisInputs { p1: md_pad(k1), p2: md_pad(k2) };
            let mut p = ConstantInputPoller(&inputs);
            while !matches!(e.tick(&mut a.screen, &mut a.sound, &mut p, &mut a.save), Ok(TickEffect::FrameRendered) | Err(_)) {}
        }
        Some(Core::Sms(e, _)) => {
            let mut inputs = SmsGgInputs::default();
            for (k, pl) in [(k1, Player::One), (k2, Player::Two)] {
                for (bit, b) in [(1, S::Button1), (2, S::Button2), (16, S::Right), (32, S::Left), (64, S::Up), (128, S::Down)] { inputs.set_field(b, pl, k & bit != 0); }
            }
            inputs.set_field(S::Pause, Player::One, (k1 | k2) & 8 != 0);
            let mut p = ConstantInputPoller(&inputs);
            while !matches!(e.tick(&mut a.screen, &mut a.sound, &mut p, &mut a.save), Ok(TickEffect::FrameRendered) | Err(_)) {}
        }
        None => return 0,
    }
    a.rs.run(&a.sound.q, CORE_RATE * speed / out_rate, &mut a.out);
    (a.out.len() / 2) as i32
}
#[unsafe(no_mangle)]
pub extern "C" fn emu_audio() -> *const i16 { app().out.as_ptr() }
#[unsafe(no_mangle)]
pub extern "C" fn emu_video() -> *const u8 { app().screen.px.as_ptr() }
#[unsafe(no_mangle)]
pub extern "C" fn emu_width() -> u32 { app().screen.w }
#[unsafe(no_mangle)]
pub extern "C" fn emu_height() -> u32 { app().screen.h }
#[unsafe(no_mangle)]
pub extern "C" fn emu_aspect() -> f64 { app().screen.aspect }
#[unsafe(no_mangle)]
pub extern "C" fn emu_fps() -> f64 { let f = app().screen.fps; if f > 0.0 { f } else { 60.0 } }
#[unsafe(no_mangle)]
pub extern "C" fn emu_save_dirty() -> i32 { i32::from(std::mem::take(&mut app().save.dirty)) }
#[unsafe(no_mangle)]
pub extern "C" fn emu_blob() -> *const u8 { app().blob.as_ptr() }
#[unsafe(no_mangle)]
pub extern "C" fn emu_blob_free() { app().blob = vec![]; }
#[unsafe(no_mangle)]
pub extern "C" fn emu_save_get() -> usize { let a = app(); a.blob = a.save.data.clone(); a.blob.len() }
#[unsafe(no_mangle)]
pub unsafe extern "C" fn emu_save_put(p: *const u8, n: usize) -> i32 {
    let a = app();
    let has = match &a.core { Some(Core::Md(e, _)) => e.has_sram(), Some(Core::Sms(e, _)) => e.has_sram(), None => false };
    if !has { return 0; }
    a.save.data = unsafe { std::slice::from_raw_parts(p, n) }.to_vec();
    i32::from(a.start())
}
#[unsafe(no_mangle)]
pub extern "C" fn emu_state_get() -> usize {
    let a = app();
    let r = match &a.core { Some(Core::Md(e, _)) => bincode::encode_to_vec(e.to_save_state(), bin()), Some(Core::Sms(e, _)) => bincode::encode_to_vec(e.to_save_state(), bin()), None => return 0 };
    a.blob = r.unwrap_or_default();
    a.blob.len()
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn emu_state_put(p: *const u8, n: usize) -> i32 {
    let d = unsafe { std::slice::from_raw_parts(p, n) };
    match &mut app().core {
        Some(Core::Md(e, _)) => bincode::decode_from_slice(d, bin()).map(|(s, _)| e.load_state(s)).is_ok().into(),
        Some(Core::Sms(e, _)) => bincode::decode_from_slice(d, bin()).map(|(s, _)| e.load_state(s)).is_ok().into(),
        None => 0,
    }
}
#[unsafe(no_mangle)]
pub extern "C" fn emu_cheats_clear() {
    match &mut app().core {
        Some(Core::Md(e, c)) => { c.cheat_codes.clear(); e.reload_config(c); }
        Some(Core::Sms(e, c)) => { c.cheat_codes.clear(); e.reload_config(c); }
        None => {}
    }
}
/// Строки через \n. Возвращает число принятых.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn emu_cheat_add(p: *const u8, n: usize) -> i32 {
    let Ok(text) = std::str::from_utf8(unsafe { std::slice::from_raw_parts(p, n) }) else { return 0 };
    let lines = text.lines().map(str::trim).filter(|l| !l.is_empty());
    let mut ok = 0;
    match &mut app().core {
        Some(Core::Md(e, c)) => {
            for l in lines { if let Some(v) = GenesisCheatCodeType::guess_from(l).and_then(|t| t.decode(l)) { c.cheat_codes.push(v); ok += 1; } }
            e.reload_config(c);
        }
        Some(Core::Sms(e, c)) => {
            for l in lines { if let Some(v) = SmsGgCheatCodeType::guess_from(l).and_then(|t| t.decode(l)) { let v: ByteCheatCodeU16Address = v; c.cheat_codes.push(v); ok += 1; } }
            e.reload_config(c);
        }
        None => {}
    }
    ok
}
