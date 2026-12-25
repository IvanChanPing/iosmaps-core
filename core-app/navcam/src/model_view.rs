//! model_view: which 3D trees and special buildings a picture needs, and how detailed each tree must be. Called per model by vk_renderer.cpp.
//!
//! Why (owner 2026-12-25 "Sig lag wit tre", phone log of build 186): the level was picked once per map tile from the zoom alone, so in the tilted view
//! the trees at the horizon had as many corners as the nearest one (1839 instead of 126 on average), and those beside the screen were drawn too.
//! Now each tree is measured where it stands. The limits 60 and 20 pixels are OURS as before (the old app's); Apple's models have three levels, how
//! iOS chooses between them is not read.

/// Smaller than this many pixels: not drawn.
const NOTHING: f32 = 1.5;
const LIMITS: [f32; 2] = [60.0, 20.0];

/// `m`: model -> clip, column by column. `lo`, `hi`: the model's box. False = certainly beside, above or below the picture, or behind the camera.
fn in_view(m: &[f32; 16], lo: [f32; 3], hi: [f32; 3]) -> bool {
    let mut outside = [0; 5];
    for corner in 0..8 {
        let p = [0, 1, 2].map(|i| if corner >> i & 1 == 0 { lo[i] } else { hi[i] });
        let at = |row: usize| m[row] * p[0] + m[4 + row] * p[1] + m[8 + row] * p[2] + m[12 + row];
        let (x, y, w) = (at(0), at(1), at(3));
        for (n, out) in outside.iter_mut().zip([x < -w, x > w, y < -w, y > w, w <= 0.0]) { *n += out as i32; }
    }
    outside.iter().all(|&n| n < 8)
}

/// Level of detail 0 (finest) to 2 for a tree, None = not drawn. `scale`: the size of the model along its axes, all in one unit; a tree model is 1 high.
/// `screen`: pixels. The size is the tree's height at its place, no matter from which side it is seen.
fn level(m: &[f32; 16], lo: [f32; 3], hi: [f32; 3], scale: [f32; 3], screen: [f32; 2]) -> Option<usize> {
    if !in_view(m, lo, hi) { return None; }
    let w = m[15];
    if w <= 0.0 { return Some(0); }   // its foot is behind the camera, the tree reaches into the picture
    // How far one unit along each axis goes on the screen; seen from any side the squares of the three add up to 2.
    let mut sum = 0.0;
    for (axis, size) in scale.iter().enumerate() {
        let c = &m[4 * axis..4 * axis + 4];
        for i in 0..2 { sum += ((c[i] - m[12 + i] * c[3] / w) / w * screen[i] / 2.0 / size).powi(2); }
    }
    let pixels = (sum / 2.0).sqrt() * scale[2];
    if pixels.is_nan() || pixels < NOTHING { return None; }
    Some(LIMITS.iter().position(|&l| pixels >= l).unwrap_or(LIMITS.len()))
}

/// 0..2, -1 = not drawn.
/// # Safety
/// `m` = 16 numbers, `lo`, `hi`, `scale` = 3 each.
#[no_mangle]
pub unsafe extern "C" fn tree_level(m: *const [f32; 16], lo: *const [f32; 3], hi: *const [f32; 3], scale: *const [f32; 3], width: f32, height: f32) -> i32 {
    level(&*m, *lo, *hi, *scale, [width, height]).map_or(-1, |l| l as i32)
}
/// # Safety
/// As tree_level.
#[no_mangle]
pub unsafe extern "C" fn model_in_view(m: *const [f32; 16], lo: *const [f32; 3], hi: *const [f32; 3]) -> bool { in_view(&*m, *lo, *hi) }

#[cfg(test)]
mod tests {
    use super::*;
    const LO: [f32; 3] = [-0.5, -0.5, 0.0];
    const HI: [f32; 3] = [0.5, 0.5, 1.0];
    const SCREEN: [f32; 2] = [1000.0, 2000.0];

    /// A camera that looks level along y, a tree `size` metres high `away` metres in front and `aside` metres to the right.
    fn ahead(size: f32, away: f32, aside: f32) -> [f32; 16] {
        // clip x = 2 * x, clip y = z (half as wide as high), w = y
        [2.0 * size, 0.0, 0.0, 0.0,  0.0, 0.0, 0.0, size,  0.0, size, 0.0, 0.0,  2.0 * aside, 0.0, 0.0, away]
    }
    #[test] fn a_far_tree_needs_less_than_a_near_one() {
        let at = |away| level(&ahead(10.0, away, 0.0), LO, HI, [10.0; 3], SCREEN);
        assert_eq!([at(50.0), at(300.0), at(800.0), at(9000.0)], [Some(0), Some(1), Some(2), None]);   // 200, 33, 12.5 and 1.1 pixels
    }
    #[test] fn a_tree_beside_or_behind_the_picture_is_not_drawn() {
        assert_eq!(level(&ahead(10.0, 50.0, 60.0), LO, HI, [10.0; 3], SCREEN), None);
        assert_eq!(level(&ahead(10.0, -50.0, 0.0), LO, HI, [10.0; 3], SCREEN), None);
        assert_eq!(level(&ahead(10.0, 50.0, 28.0), LO, HI, [10.0; 3], SCREEN), Some(0));   // its foot is outside, its crown reaches in
    }
    #[test] fn on_the_flat_map_the_size_does_not_depend_on_the_side_it_is_seen_from() {
        for tilt in [0.0f32, 45.0, 80.0] {
            let (s, c) = tilt.to_radians().sin_cos();
            for metres in [5.0f32, 15.0, 40.0] {   // 2 pixels per metre
                let (x, y) = (2.0 * 2.0 / SCREEN[0] * metres, 2.0 * 2.0 / SCREEN[1] * metres);
                let m = [x, 0.0, 0.0, 0.0,  0.0, y * c, 0.0, 0.0,  0.0, -y * s, 0.0, 0.0,  0.0, 0.0, 0.0, 1.0];
                assert_eq!(level(&m, LO, HI, [metres; 3], SCREEN), Some(if metres * 2.0 >= 60.0 { 0 } else if metres * 2.0 >= 20.0 { 1 } else { 2 }), "{tilt} {metres}");
            }
        }
    }
    #[test] fn a_large_model_around_the_camera_stays() { assert!(in_view(&ahead(1.0, 5.0, 0.0), [-300.0; 3], [300.0; 3])); }
}
