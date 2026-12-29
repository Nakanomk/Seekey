//! Seekey's private StackLife receiver. The framebuffer-effect element's *geometry* is also
//! Smithay's donor damage dependency, so it includes the recording margin, not just the pill.

use std::rc::Rc;
use std::sync::{Arc, LazyLock};

use arrayvec::ArrayVec;
use glam::{Mat3, Vec2};
use smithay::backend::allocator::Fourcc;
use smithay::backend::renderer::gles::{
    ffi, GlesError, GlesFrame, GlesRenderer, GlesTexProgram, GlesTexture, Uniform,
};
use smithay::backend::renderer::{
    Bind, Frame as _, FrameContext as _, Offscreen, Renderer as _, Texture as _,
};
use smithay::utils::{Buffer, Logical, Physical, Point, Rectangle, Size, Transform};
use wayland_server::protocol::wl_surface::WlSurface;
use wayland_server::Resource as _;

use super::FramebufferEffect;
use crate::protocols::seekey_stacklife::{bubbles, Bubble};
use crate::render_helpers::background_effect::{BackgroundEffectElement, RenderParams};
use crate::render_helpers::damage::ExtraDamage;
use crate::render_helpers::shaders::{mat3_uniform, Shaders};
use crate::render_helpers::RenderTarget;

#[path = "stacklife_budget.rs"]
mod budget;
pub(crate) use budget::Account;
use budget::{Reservation, Scope};

// Each target class pools *all* its outputs and clients, including repeated
// screenshot/cast requests. Only counters are shared, never donor pixels.
static TARGETS: LazyLock<[Arc<Account>; RenderTarget::COUNT]> =
    LazyLock::new(|| std::array::from_fn(|_| Arc::new(Account::target())));

type Rect = Rectangle<f64, Logical>;

pub(super) fn report_failure(error: &GlesError) {
    static FIRST: std::sync::Once = std::sync::Once::new();
    FIRST.call_once(|| warn!("StackLife GPU effect failed; using the flat surface fill: {error:?}"));
}

fn pill(b: &Bubble) -> Rect {
    Rectangle::new(
        (f64::from(b.x), f64::from(b.y)).into(),
        (f64::from(b.w), f64::from(b.h)).into(),
    )
}

fn pad(r: Rect, d: f64) -> Rect {
    Rectangle::new(
        (r.loc.x - d, r.loc.y - d).into(),
        (r.size.w + 2. * d, r.size.h + 2. * d).into(),
    )
}

#[derive(Debug)]
pub struct StackLife(Arc<Scene>);

#[derive(Debug)]
struct Scene {
    client: Option<Arc<Account>>,
    bubbles: Arc<[Bubble]>,
    groups: Vec<Group>,
    surface: Rect,
    scale: f64,
    kernel: Kernel,
}

#[derive(Debug)]
struct Group {
    bounds: Rect,
    members: u32,
    effect: FramebufferEffect,
    material_damage: ExtraDamage,
}

#[derive(Debug)]
pub(super) struct Material {
    scene: Arc<Scene>,
    group: usize,
    pub(super) alpha: f32,
    pub(super) flat: bool,
    scope: Option<Scope>,
}

impl StackLife {
    pub fn update(
        slot: &mut Option<Self>,
        wl_surface: &WlSurface,
        size: Size<f64, Logical>,
        scale: f64,
    ) {
        let bubbles = bubbles(wl_surface);
        if bubbles.is_empty() {
            *slot = None;
            return;
        }
        let surface = Rectangle::from_size(size);
        let old = slot.as_ref().map(|s| &*s.0);
        if old.is_some_and(|s| {
            s.scale == scale && s.surface == surface && Arc::ptr_eq(&s.bubbles, &bubbles)
        }) {
            return;
        }
        let kernel = old
            .filter(|s| s.scale == scale)
            .map_or_else(|| Kernel::new(scale), |s| s.kernel);
        let mut bounds = ArrayVec::<(Rect, u32), 20>::new();
        for (i, b) in bubbles.iter().enumerate() {
            if b.opacity == 0 {
                continue;
            }
            let Some(visible) = pill(b).intersection(surface) else {
                continue;
            };
            let depth = 24. * (f64::from(b.h) / 64.).min(1.);
            let margin = depth.max(10.).max(13. * kernel.level / scale) + 1. / scale;
            let mut r = pad(visible, margin)
                .to_physical_precise_up::<_, i32>(scale)
                .to_f64()
                .to_logical(scale);
            let mut mask = 1 << i;
            // Each overlapping family captures ONCE, before drawing any of its shadows or
            // materials. Far apart receivers do not force filtering the empty desktop between.
            while let Some(j) = bounds.iter().position(|(other, _)| r.overlaps(*other)) {
                let (other, members) = bounds.swap_remove(j);
                r = r.merge(other);
                mask |= members;
            }
            bounds.push((r, mask));
        }
        bounds.sort_unstable_by_key(|(_, mask)| mask.trailing_zeros());
        let make_group = |(bounds, members): (Rect, u32)| {
            let previous = old.and_then(|s| {
                s.groups.iter().find(|g| g.members.trailing_zeros() == members.trailing_zeros())
            });
            let mut material_damage = previous
                .map_or_else(ExtraDamage::new, |g| g.material_damage.clone());
            let mut effect = previous.map_or_else(FramebufferEffect::new, |g| g.effect.clone());
            if let (Some(prev), Some(scene)) = (previous, old) {
                if prev.bounds != bounds
                    || prev.members != members
                    || scene.scale != scale
                    || scene.surface != surface
                    || bubbles.iter().enumerate().any(|(i, b)| {
                        members & (1 << i) != 0 && scene.bubbles.get(i) != Some(b)
                    })
                {
                    material_damage.damage_all();
                }
                if scene.scale != scale {
                    effect.damage();
                }
            }
            Group { bounds, members, effect, material_damage }
        };
        let groups = bounds.into_iter().map(make_group).collect();
        let client = wl_surface.client().and_then(|client| {
            let data = client.get_data::<crate::niri::ClientState>()?;
            Some(data.stacklife_budget.get_or_init(|| Arc::new(Account::client())).clone())
        });
        *slot = Some(Self(Arc::new(Scene {
            client,
            bubbles,
            groups,
            surface,
            scale,
            kernel,
        })));
    }

    pub fn render(
        &self,
        ns: Option<usize>,
        target: RenderTarget,
        location: Point<f64, Logical>,
        alpha: f32,
        flat: bool,
        mut push: impl FnMut(BackgroundEffectElement),
    ) {
        let scope = self.0.client.as_ref().map(|client| Scope {
            client: client.clone(), target: TARGETS[target as usize].clone(),
        });
        for (index, group) in self.0.groups.iter().enumerate() {
            let mut geometry = group.bounds;
            geometry.loc += location;
            let params = RenderParams {
                geometry,
                subregion: None,
                clip: None,
                scale: self.0.scale,
            };
            let mut element = group.effect.render(ns, params, None, 0., 1.);
            element.stacklife = Some(Material {
                scene: self.0.clone(),
                group: index,
                alpha,
                flat: flat || scope.is_none(),
                scope: scope.clone(),
            });
            // Damage *above* capture: changing a tint, shape or fade still redraws the
            // capsule, but doesn't rerecord/refilter unchanged windows below that capsule.
            push(group.material_damage.render(geometry).into());
            push(element.into());
        }
    }
}

// Port of Miuix BlurEffect.kt at 66248bacc (Apache-2.0, Copyright 2026 compose-miuix-ui
// contributors): quarter-octave level, implied box variance and normalized paired 27-tap kernel.
#[derive(Debug, Copy, Clone)]
struct Kernel {
    level: f64,
    offsets: [[f32; 4]; 2],
    weights: [[f32; 4]; 2],
}

impl Kernel {
    fn new(scale: f64) -> Self {
        let sigma = 4. * scale * 0.45;
        let octave = ((sigma / 2.5).clamp(1., 16.).log2() * 4.).round() / 4.;
        let level = octave.exp2();
        let i = (octave as usize).min(3);
        let boxes = [0., 3.0265, 7.5625, 9., 202.696];
        let implied = boxes[i] + (boxes[i + 1] - boxes[i]) * (octave - i as f64);
        let variance = ((sigma * sigma - implied) / (level * level)).max(0.1);
        let mut kernel = Self {
            level,
            offsets: [[0.; 4]; 2],
            weights: [[0.; 4]; 2],
        };
        if variance > 0.25 {
            let raw: [f64; 14] = std::array::from_fn(|i| (-0.5 * (i * i) as f64 / variance).exp());
            let sum = raw[0] + 2. * raw[1..].iter().sum::<f64>();
            for j in 0..7 {
                let k = 2 * j + 1;
                let a = raw[k];
                let b = raw.get(k + 1).copied().unwrap_or(0.);
                let weight = (a + b) / sum;
                if weight < 0.002 {
                    break;
                }
                kernel.weights[j / 4][j % 4] = weight as f32;
                kernel.offsets[j / 4][j % 4] = (k as f64 + b / (a + b)) as f32;
            }
        }
        kernel
    }
}

pub(super) fn texture(
    renderer: &mut GlesRenderer,
    size: Size<i32, Buffer>,
) -> Result<GlesTexture, GlesError> {
    let texture: GlesTexture = renderer.create_buffer(Fourcc::Abgr8888, size)?;
    // Offscreen::create_buffer creates a raw texture; unlike a surface import it does NOT
    // initialize WRAP_S/T. Repeat would leak pixels from the opposite side at output edges.
    renderer.with_context(|gl| unsafe {
        gl.BindTexture(ffi::TEXTURE_2D, texture.tex_id());
        gl.TexParameteri(ffi::TEXTURE_2D, ffi::TEXTURE_WRAP_S, ffi::CLAMP_TO_EDGE as i32);
        gl.TexParameteri(ffi::TEXTURE_2D, ffi::TEXTURE_WRAP_T, ffi::CLAMP_TO_EDGE as i32);
        gl.BindTexture(ffi::TEXTURE_2D, 0);
    })?;
    Ok(texture)
}

fn recorded_size(full: Size<i32, Buffer>, level: f64) -> Size<i32, Buffer> {
    let reduced = |v| ((f64::from(v) / level).round() as i32).max(1);
    Size::new(reduced(full.w), reduced(full.h))
}

#[derive(Debug, Copy, Clone, PartialEq)]
struct MaskKey {
    w: i32,
    h: i32,
    radius: i32,
    scale: f32,
    crop: Rectangle<i32, Buffer>,
}

#[derive(Debug)]
struct Mask {
    texture: GlesTexture,
    _memory: Reservation,
}

#[derive(Debug, Default)]
struct Masks {
    entries: Vec<Option<(MaskKey, Rc<Mask>)>>,
    members: u32,
}

#[derive(Debug, Default)]
pub(super) struct Cache {
    pub(super) scratch: Vec<GlesTexture>,
    damage: Vec<Rectangle<i32, Physical>>,
    masks: Masks,
    capture: Option<(Size<i32, Buffer>, Reservation)>,
}

impl Masks {
    fn retain_members(&mut self, members: u32) {
        if members != self.members {
            self.members = members;
            self.entries.truncate((u32::BITS - members.leading_zeros()) as usize);
            for (i, slot) in self.entries.iter_mut().enumerate() {
                if members & (1 << i) == 0 {
                    *slot = None;
                }
            }
        }
    }

    fn get(
        &mut self,
        frame: &mut GlesFrame<'_, '_>,
        i: usize,
        key: MaskKey,
        scope: &Scope,
    ) -> Result<Option<&GlesTexture>, GlesError> {
        let cached = self.entries.get(i).and_then(Option::as_ref);
        if cached.is_none_or(|(k, _)| *k != key) {
            // Retire a changed mask before reserving its replacement. Identical
            // keys share both the texture and its charge until the last slot drops.
            if let Some(slot) = self.entries.get_mut(i) { *slot = None; }
            let shared = self.entries.iter().flatten().find(|(k, _)| *k == key);
            let mask = if let Some((_, mask)) = shared {
                mask.clone()
            } else {
                let pixels = (key.crop.size.w as u64).saturating_mul(key.crop.size.h as u64);
                let dim = |v: i32| ((f64::from(v) + 20.) * f64::from(key.scale)).ceil() as u64;
                let work = dim(key.w).saturating_mul(dim(key.h)).max(pixels);
                // Include the temporary CPU A8 and an RGBA-sized driver allocation.
                let Some(memory) = scope.reserve(pixels.saturating_mul(5), work) else {
                    return Ok(None);
                };
                let texture = super::stacklife_shadow::mask(
                    frame.renderer().as_mut(), key.w as f32 * key.scale,
                    key.h as f32 * key.scale, key.radius as f32 * key.scale,
                    key.scale, key.crop,
                )?;
                Rc::new(Mask { texture, _memory: memory })
            };
            if self.entries.len() <= i {
                self.entries.resize_with(i + 1, || None);
            }
            self.entries[i] = Some((key, mask));
        }
        Ok(self.entries[i].as_ref().map(|(_, m)| &m.texture))
    }
}

impl Material {
    pub(super) fn matches_cache(&self, cache: &Cache) -> bool {
        self.scope.as_ref().is_some_and(|scope|
            cache.capture.as_ref().is_some_and(|(_, r)| scope.same(&r.scope)))
    }

    pub(super) fn prepare_capture(&self, full: Size<i32, Buffer>, cache: &mut Cache,
                                  framebuffer: &mut Option<GlesTexture>) -> bool {
        let Some(scope) = &self.scope else { return false; };
        if full.w <= 0 || full.h <= 0 { return false; }
        let pixels = (full.w as u64) * (full.h as u64);
        if self.matches_cache(cache) && cache.capture.as_ref().is_some_and(|(size, _)| *size == full) {
            return scope.work(pixels);
        }
        *framebuffer = None;
        cache.scratch.clear();
        cache.masks = Masks::default();
        cache.capture = None;
        // level <= 16: donor, at most three reductions, two Gaussian passes,
        // and one in-flight replacement. Each plane is at most full-size RGBA.
        cache.capture = scope.reserve(pixels.saturating_mul(7 * 4), pixels).map(|r| (full, r));
        cache.capture.is_some()
    }

    pub(super) fn first_size(&self, full: Size<i32, Buffer>) -> Size<i32, Buffer> {
        recorded_size(full, self.scene.kernel.level.min(2.))
    }

    pub(super) fn gaussian(
        &self,
        renderer: &mut GlesRenderer,
        source: &GlesTexture,
        full: Size<i32, Buffer>,
        scratch: &mut Vec<GlesTexture>,
    ) -> Result<Option<GlesTexture>, GlesError> {
        let Some(programs) = &Shaders::get(renderer).stacklife else {
            return Ok(None);
        };
        let program = programs.gaussian.clone();
        let kernel = &self.scene.kernel;
        let level = kernel.level;
        let mut covered = level.min(2.);
        let mut index = 0;
        let mut input = source.clone();
        let mut pass = |size: Size<i32, Buffer>, mode: f32, step: [f32; 2]| -> Result<(), GlesError> {
            if index == scratch.len() {
                scratch.push(texture(renderer, size)?);
            } else if scratch[index].size() != size {
                scratch[index] = texture(renderer, size)?;
            }
            let output = &mut scratch[index];
            let uniforms = [
                Uniform::new("first_pass", mode),
                Uniform::new("texel_step", step),
                Uniform::new("offsets0", kernel.offsets[0]),
                Uniform::new("offsets1", kernel.offsets[1]),
                Uniform::new("weights0", kernel.weights[0]),
                Uniform::new("weights1", kernel.weights[1]),
            ];
            filter_pass(renderer, &input, output, &program, &uniforms)?;
            input = output.clone();
            index += 1;
            Ok(())
        };
        // DrawBackdropModifier.kt: initial hardware bilinear record at <=2x, then as many
        // full 4x, 2x and final fractional box reductions as the selected level requires.
        while covered < level {
            let four = covered * 4. <= level;
            let next = (covered * if four { 4. } else { 2. }).min(level);
            let src_size = recorded_size(full, covered);
            let tap = if four { 1. } else { 0.25 };
            let step = [tap / src_size.w as f32, tap / src_size.h as f32];
            pass(recorded_size(full, next), -1., step)?;
            covered = next;
        }
        let size = recorded_size(full, level);
        pass(size, 1., [1. / size.w as f32, 0.])?;
        pass(size, 0., [0., 1. / size.h as f32])?;
        scratch.truncate(index);
        Ok(Some(input))
    }

    pub(super) fn draw(
        &self,
        frame: &mut GlesFrame<'_, '_>,
        texture: &GlesTexture,
        mut crop: Rect,
        dst: Rectangle<i32, Physical>,
        damage: &[Rectangle<i32, Physical>],
        cache: &mut Cache,
    ) -> Result<(), GlesError> {
        let Some(programs) = &Shaders::get_from_frame(frame).stacklife else {
            return Ok(());
        };
        let program = programs.material.clone();
        let transform = frame.transformation();
        let rotation = Mat3::from_translation(Vec2::splat(0.5))
            * Mat3::from_cols_array(transform.matrix().as_ref())
            * Mat3::from_translation(Vec2::splat(-0.5));
        let group = &self.scene.groups[self.group];
        cache.masks.retain_members(group.members);
        crop.loc += group.bounds.loc;
        let dst_scale = dst.size.to_f64() / crop.size;
        let level_size = if self.scene.kernel.level > 1. {
            [texture.width() as f32, texture.height() as f32]
        } else {
            [0., 0.]
        };
        let clipped = &mut cache.damage;
        for (i, b) in self.scene.bubbles.iter().enumerate() {
            if group.members & (1 << i) == 0 {
                continue;
            }
            let pill = pill(b);
            let Some(mut visible) = pad(pill, 10. + 1. / self.scene.scale)
                .intersection(self.scene.surface)
            else {
                continue;
            };
            visible.loc -= crop.loc;
            let region = visible.to_physical_precise_up(dst_scale);
            clipped.clear();
            clipped.extend(damage.iter().filter_map(|r| r.intersection(region)));
            if clipped.is_empty() {
                continue;
            }
            // Cache the native shape mask, never donor pixels. Crop is relative to the full
            // padded mask and does not depend on this frame's damage, ink, tint or fade.
            let mask_bounds = pad(pill, 10.);
            let Some(mut visible_mask) = mask_bounds
                .intersection(crop)
                .and_then(|r| r.intersection(self.scene.surface))
            else {
                continue;
            };
            visible_mask.loc -= mask_bounds.loc;
            let scale = self.scene.scale;
            let relative = pad(visible_mask, 1. / scale).to_physical_precise_up::<_, i32>(scale);
            let full = Rectangle::<i32, Physical>::from_size(
                mask_bounds.size.to_physical(scale).to_i32_ceil(),
            );
            let Some(relative) = relative.intersection(full) else {
                continue;
            };
            let mask_crop = relative.to_logical(1)
                .to_buffer(1, Transform::Normal, &full.size.to_logical(1));
            let key = MaskKey {
                w: b.w,
                h: b.h,
                radius: b.radius,
                scale: scale as f32,
                crop: mask_crop,
            };
            let mask = match cache.masks.get(frame, i, key, self.scope.as_ref().unwrap()) {
                Ok(Some(mask)) => mask,
                Ok(None) => {
                    self.flat_pill(frame, b, crop, dst, clipped)?;
                    continue;
                }
                Err(err) => {
                    report_failure(&err);
                    self.flat_pill(frame, b, crop, dst, clipped)?;
                    continue;
                }
            };
            let offset = crop.loc - pill.loc;
            let px = Vec2::new(b.w as f32, b.h as f32);
            let input_to_geo = Mat3::from_translation(Vec2::new(offset.x as f32, offset.y as f32) / px)
                * Mat3::from_scale(Vec2::new(crop.size.w as f32, crop.size.h as f32) / px)
                * rotation;
            let rgba = |color: u32| color.to_be_bytes().map(|c| f32::from(c) / 255.);
            let mut tint = rgba(b.tint);
            if !b.tinted {
                tint[3] = -1.;
            }
            let uniforms = [
                mat3_uniform("input_to_geo", input_to_geo),
                mat3_uniform("geo_to_input", input_to_geo.inverse()),
                Uniform::new("geo_size", px.to_array()),
                Uniform::new("corner_radius", b.radius as f32),
                Uniform::new("niri_scale", self.scene.scale as f32),
                Uniform::new("bubble_tint", tint),
                Uniform::new("wash", rgba(b.wash)),
                Uniform::new("dark", if b.dark { 1f32 } else { 0. }),
                Uniform::new("level_size", level_size),
                Uniform::new("shadow_tex", 1i32),
                Uniform::new("shadow_crop", [
                    mask_crop.loc.x as f32, mask_crop.loc.y as f32,
                    mask_crop.size.w as f32, mask_crop.size.h as f32,
                ]),
            ];
            frame.with_context(|gl| unsafe {
                gl.ActiveTexture(ffi::TEXTURE1);
                gl.BindTexture(ffi::TEXTURE_2D, mask.tex_id());
                gl.ActiveTexture(ffi::TEXTURE0);
            })?;
            let result = frame.render_texture_from_to(
                texture, Rectangle::from_size(texture.size().to_f64()), dst, clipped, &[],
                transform.invert(), self.alpha * f32::from(b.opacity) / 65535.,
                Some(&program), &uniforms,
            );
            frame.with_context(|gl| unsafe {
                gl.ActiveTexture(ffi::TEXTURE1);
                gl.BindTexture(ffi::TEXTURE_2D, 0);
                gl.ActiveTexture(ffi::TEXTURE0);
            })?;
            if let Err(err) = result {
                report_failure(&err);
                self.flat_pill(frame, b, crop, dst, clipped)?;
            }
        }
        Ok(())
    }

    pub(super) fn draw_flat(
        &self,
        frame: &mut GlesFrame<'_, '_>,
        src: Rectangle<f64, Buffer>,
        dst: Rectangle<i32, Physical>,
        damage: &[Rectangle<i32, Physical>],
    ) -> Result<(), GlesError> {
        let group = &self.scene.groups[self.group];
        let mut crop = src.to_logical(1., Transform::Normal, &src.size);
        crop.loc += group.bounds.loc;
        for (i, b) in self.scene.bubbles.iter().enumerate() {
            if group.members & (1 << i) != 0 {
                self.flat_pill(frame, b, crop, dst, damage)?;
            }
        }
        Ok(())
    }

    // Only on an opt-in layer whose current renderer can't supply the optical effect. Use the
    // client's actual CSS fill, without depending on any optional shader or a readable donor.
    fn flat_pill(
        &self,
        frame: &mut GlesFrame<'_, '_>,
        b: &Bubble,
        crop: Rect,
        dst: Rectangle<i32, Physical>,
        damage: &[Rectangle<i32, Physical>],
    ) -> Result<(), GlesError> {
        let [r, g, blue, a] = b.solid.to_be_bytes().map(|x| f32::from(x) / 255.);
        let a = a * self.alpha * f32::from(b.opacity) / 65535.;
        if a == 0. {
            return Ok(());
        }
        let p = pill(b);
        let Some(mut clip) = p.intersection(self.scene.surface).and_then(|r| r.intersection(crop))
        else {
            return Ok(());
        };
        let scale = dst.size.to_f64() / crop.size;
        clip.loc -= crop.loc;
        let clip: Rectangle<i32, Physical> = clip.to_physical_precise_round(scale);
        let radius = f64::from(b.radius).min(p.size.w / 2.).min(p.size.h / 2.);
        let x = (p.loc.x - crop.loc.x) * scale.x;
        let mut rows = Vec::<Rectangle<i32, Physical>>::new();
        for d in damage {
            let Some(d) = d.intersection(clip) else {
                continue;
            };
            for (y, h, center) in flat_bands(clip, d) {
                let local_y = center / scale.y + crop.loc.y - p.loc.y;
                let dy = (radius - local_y.min(p.size.h - local_y)).clamp(0., radius);
                let inset = radius - (radius * radius - dy * dy).sqrt();
                let left = ((x + inset * scale.x - 0.5).ceil() as i32).max(d.loc.x);
                let right = ((x + (p.size.w - inset) * scale.x - 0.5).ceil() as i32)
                    .min(d.loc.x + d.size.w);
                if right > left {
                    if let Some(last) = rows.last_mut() {
                        if last.loc.x == left && last.size.w == right - left && last.loc.y + last.size.h == y {
                            last.size.h += h;
                            continue;
                        }
                    }
                    rows.push(Rectangle::new((left, y).into(), (right - left, h).into()));
                }
            }
        }
        frame.draw_solid(dst, &rows, [r * a, g * a, blue * a, a].into())
    }
}

// Bound fallback work to 32 bands. Sample each band at its original center
// even when only part of it is damaged, or the rounded ends change on repaint.
fn flat_bands(
    clip: Rectangle<i32, Physical>,
    damage: Rectangle<i32, Physical>,
) -> impl Iterator<Item = (i32, i32, f64)> {
    let band = (clip.size.h.max(1) as u32).div_ceil(32) as i32;
    let start = damage.loc.y - (damage.loc.y - clip.loc.y) % band;
    let end = damage.loc.y + damage.size.h;
    (start..end).step_by(band as usize).map(move |top| {
        let bottom = top.saturating_add(band).min(clip.loc.y + clip.size.h);
        let y = top.max(damage.loc.y);
        let center = f64::from(top) + f64::from(bottom - top) * 0.5;
        (y, bottom.min(end) - y, center)
    })
}

#[cfg(test)]
mod capture_budget_tests {
    use super::*;

    #[test]
    fn partial_flat_repaint_keeps_the_same_corner_samples() {
        let clip = Rectangle::new((10, 7).into(), (80, 43).into());
        let full = flat_bands(clip, clip)
            .flat_map(|(_, h, center)| std::iter::repeat_n(center, h as usize));
        let partial = (7..50).map(|y| {
            let damage = Rectangle::new((10, y).into(), (80, 1).into());
            let (top, h, center) = flat_bands(clip, damage).next().unwrap();
            assert_eq!((top, h), (y, 1));
            center
        });
        assert!(full.eq(partial));
    }

    #[test]
    fn refused_resize_drops_old_capture_and_admits_small_receiver_again() {
        let client = Arc::new(Account::client());
        let material = Material {
            scene: Arc::new(Scene { client: Some(client.clone()), bubbles: Arc::default(),
                groups: Vec::new(), surface: Rect::default(), scale: 1., kernel: Kernel::new(1.) }),
            group: 0, flat: false, alpha: 1.,
            scope: Some(Scope { client, target: Arc::new(Account::target()) }),
        };
        let mut cache = Cache::default();
        let mut fb = None;
        assert!(material.prepare_capture((80, 32).into(), &mut cache, &mut fb));
        assert!(material.matches_cache(&cache));
        assert!(!material.prepare_capture((1024, 768).into(), &mut cache, &mut fb));
        assert!(!material.matches_cache(&cache)); // draw must not reuse an older donor.
        assert!(material.prepare_capture((80, 32).into(), &mut cache, &mut fb));
    }
}

fn filter_pass(
    renderer: &mut GlesRenderer,
    src: &GlesTexture,
    dst: &mut GlesTexture,
    program: &GlesTexProgram,
    uniforms: &[Uniform<'_>],
) -> Result<(), GlesError> {
    let size = dst.size().to_logical(1, Transform::Normal).to_physical(1);
    let rect = Rectangle::from_size(size);
    let mut target = renderer.bind(dst)?;
    let mut frame = renderer.render(&mut target, size, Transform::Normal)?;
    frame.render_texture_from_to(
        src, Rectangle::from_size(src.size().to_f64()), rect, &[rect], &[rect],
        Transform::Normal, 1., Some(program), uniforms,
    )?;
    let _ = frame.finish()?;
    Ok(())
}
