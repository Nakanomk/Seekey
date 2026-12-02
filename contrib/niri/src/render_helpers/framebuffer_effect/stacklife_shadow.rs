// Copyright 2024 The Android Open Source Project
// SPDX-License-Identifier: Apache-2.0
// Adapted from Compose DropShadowPainter.kt / Blur.android.kt. Rather than
// copying the mask to an Android Bitmap, render the visible portion into A8
// with the same native SkCanvas round-rect and normal SkMaskFilter.

use skia_safe::{surfaces, BlurStyle, ImageInfo, MaskFilter, Paint, Rect};
use smithay::backend::renderer::gles::{ffi, GlesError, GlesRenderer, GlesTexture};
use smithay::utils::{Buffer, Rectangle};

fn rasterize(
    w: f32,
    h: f32,
    radius: f32,
    scale: f32,
    crop: Rectangle<i32, Buffer>,
) -> Result<Vec<u8>, GlesError> {
    let info = ImageInfo::new_a8((crop.size.w, crop.size.h));
    let len = (crop.size.w as usize)
        .checked_mul(crop.size.h as usize)
        .ok_or(GlesError::UnexpectedSize)?;
    let mut pixels = Vec::new();
    pixels.try_reserve_exact(len).map_err(|_| GlesError::MappingError)?;
    pixels.resize(len, 0);
    {
        let mut surface = surfaces::wrap_pixels(&info, &mut pixels, None, None)
            .ok_or(GlesError::UnexpectedSize)?;
        let canvas = surface.canvas();
        let inset = 10.0 * scale;
        // Android frameworks/base/libs/hwui/jni/MaskFilter.cpp: createBlur.
        // This is the SHADOW radius conversion, not Miuix's backdrop sigma.
        let sigma = 0.57735 * inset + 0.5;
        let filter = MaskFilter::blur(BlurStyle::Normal, sigma, true)
            .ok_or(GlesError::MappingError)?;
        let mut paint = Paint::default();
        paint.set_anti_alias(true).set_dither(true).set_mask_filter(filter);
        // Use the whole outline at its original phase, NOT a cropped outline.
        // The destination canvas clips automatically; there is no CPU donor.
        canvas.translate((-(crop.loc.x as f32), -(crop.loc.y as f32)));
        canvas.draw_round_rect(Rect::from_xywh(inset, inset, w, h), radius, radius, &paint);
    }
    Ok(pixels)
}

/// `crop` is a visible subrect in the physical padded mask bitmap (not in
/// surface coordinates). The returned unit-opacity texture is shared across
/// donor frames/fades; theme/opacity are applied only at composition time.
pub(super) fn mask(
    renderer: &mut GlesRenderer,
    w: f32,
    h: f32,
    radius: f32,
    scale: f32,
    crop: Rectangle<i32, Buffer>,
) -> Result<GlesTexture, GlesError> {
    let id = renderer.with_context(|gl| -> Result<_, GlesError> {
        let mut max = 0;
        unsafe { gl.GetIntegerv(ffi::MAX_TEXTURE_SIZE, &mut max) };
        if crop.size.w <= 0 || crop.size.h <= 0 || crop.size.w > max || crop.size.h > max {
            return Err(GlesError::UnexpectedSize);
        }
        let pixels = rasterize(w, h, radius, scale, crop)?;
        // GLES 2/3 both accept the unsized ALPHA / UNSIGNED_BYTE combination.
        // Upload the A8 mask directly (no expansion to RGBA or framebuffer
        // readback); texture unit 0 is Smithay's usual active donor unit.
        unsafe {
            let mut id = 0;
            let mut binding = 0;
            let mut alignment = 0;
            gl.ActiveTexture(ffi::TEXTURE0);
            gl.GetIntegerv(ffi::TEXTURE_BINDING_2D, &mut binding);
            gl.GetIntegerv(ffi::UNPACK_ALIGNMENT, &mut alignment);
            gl.GenTextures(1, &mut id);
            gl.BindTexture(ffi::TEXTURE_2D, id);
            gl.PixelStorei(ffi::UNPACK_ALIGNMENT, 1);
            gl.TexImage2D(ffi::TEXTURE_2D, 0, ffi::ALPHA as i32, crop.size.w, crop.size.h, 0,
                ffi::ALPHA, ffi::UNSIGNED_BYTE, pixels.as_ptr().cast());
            for pname in [ffi::TEXTURE_MAG_FILTER, ffi::TEXTURE_MIN_FILTER] {
                gl.TexParameteri(ffi::TEXTURE_2D, pname, ffi::LINEAR as i32);
            }
            for pname in [ffi::TEXTURE_WRAP_S, ffi::TEXTURE_WRAP_T] {
                gl.TexParameteri(ffi::TEXTURE_2D, pname, ffi::CLAMP_TO_EDGE as i32);
            }
            gl.PixelStorei(ffi::UNPACK_ALIGNMENT, alignment);
            gl.BindTexture(ffi::TEXTURE_2D, binding as u32);
            if gl.GetError() != ffi::NO_ERROR {
                gl.DeleteTextures(1, &id);
                return Err(GlesError::MappingError);
            }
            Ok(id)
        }
    })??;
    // SAFETY: id was created in this renderer, has GL_TEXTURE_2D storage, and
    // is handed off exclusively to Smithay for deletion on its GLES context.
    Ok(unsafe { GlesTexture::from_raw(renderer, Some(ffi::ALPHA), false, id, crop.size) })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn cropped_fractional_shadow_is_a_slice_of_the_full_mask() {
        let w = 101.25;
        let h = 41.25;
        let scale = 1.25;
        let r = h / 2.;
        let full = Rectangle::from_size((127, 67).into());
        let part = Rectangle::new((2, 4).into(), (25, 29).into());
        let reference = rasterize(w, h, r, scale, full).unwrap();
        let crop = rasterize(w, h, r, scale, part).unwrap();
        // The crop crosses both the translucent outer shadow and the pill.
        assert!(crop[0] < 16 && crop.last().copied().unwrap() > 200);
        for y in 0..part.size.h as usize {
            let a = (y + part.loc.y as usize) * full.size.w as usize + part.loc.x as usize;
            let b = y * part.size.w as usize;
            assert_eq!(&reference[a..a + part.size.w as usize], &crop[b..b + part.size.w as usize]);
        }
    }

    #[test]
    fn straight_edge_has_the_native_normal_mask_profile() {
        // Independent discrete reference: 10px radius -> sigma 6.2735.
        // Skia's PlanGauss uses box widths 12,12,13, a 17-texel border.
        // At signed row y, count triples (i,j,k) with i+j+k-17 <= y;
        // nearest integer of 255 * count / (12*12*13) is the A8 step response.
        let crop = Rectangle::new((74, 0).into(), (1, 20).into());
        let col = rasterize(128., 128., 16., 1., crop).unwrap();
        assert_eq!([col[0], col[4], col[9], col[10], col[15], col[19]],
                   [16, 50, 120, 135, 205, 239]);
    }
}
