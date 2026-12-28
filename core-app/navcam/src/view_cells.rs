//! view_cells: which parts of a map tile the camera sees in a tilted or turned view. Called once per drawn tile by vk_renderer.cpp; piece_blocks.hpp
//! then leaves the blocks of 128 triangles in unseen cells out.
//!
//! Why (phone log of build 186, 2026-12-25): tilted pictures at zoom 17 and closer drew up to 14 million street corners. "In sight" was a square around the
//! camera as wide as the horizon is far, behind it too, and nothing was cut at all where the ground is raised.
//!
//! The tile and a rim of 1/8 around it are cut into 8 x 8 cells. A cell is unseen only when all its corners, at the lowest and at the highest street of the
//! tile, are beyond the same edge of the picture. That never drops anything visible: every edge is a plane, and there is no division by w, so places behind
//! the camera are right too (zeux.io "View frustum culling optimization", read 2026-12-25).

/// The first cell starts this far outside the tile (tile units); lines may reach over its edge. As PieceBlocks::kRim.
const RIM: f32 = 0.125;
const CELLS: usize = 8;
/// OURS: that much beyond the edge still counts as seen, for rounding and the bend of the ground inside a cell (3 cm at level 12).
const SPARE: f32 = 1.01;
/// Below this level a cell is so large that the bend counts.
const FIRST_LEVEL: i32 = 12;

fn bernstein(t: f32) -> [f32; 4] {
    let s = 1.0 - t;
    [s * s * s, 3.0 * t * s * s, 3.0 * t * t * s, t * t * t]
}
/// One bit per edge of the picture this place is beyond.
fn beyond(c: [f32; 4]) -> u8 {
    let (x, y, w) = (c[0], c[1], c[3] * SPARE);
    [x < -w, x > w, y < -w, y > w, w <= 0.0].iter().enumerate().fold(0, |all, (i, &out)| all | (out as u8) << i)
}

/// Bit 8 * row + column, rows from the south. `r` = globe::TileRecord as numbers: 0 matrix (column by column), 16 latCoeffs, 23 > 0 = exact place instead of
/// the patch, 24 the patch, 4 x 4 points of 4 numbers. The same steps as map_globe.vert. `lift`: added to the clip place per unit of height, `low`, `high`:
/// the heights in the tile.
fn cells(r: &[f32; 96], lift: &[f32; 4], low: f32, high: f32) -> u64 {
    if r[23] > 0.0 { return u64::MAX; }
    let step = |i: usize| i as f32 * (1.0 + 2.0 * RIM) / CELLS as f32 - RIM;
    let across: [[f32; 4]; CELLS + 1] = std::array::from_fn(|i| bernstein(step(i)));
    let grid: [[u8; CELLS + 1]; CELLS + 1] = std::array::from_fn(|j| {
        let y = step(j);
        let up = bernstein(r[16] + y * (r[17] + y * (r[18] + y * r[19])));
        // The four columns of the patch at this row, already on the picture: the matrix may be applied before the mixing.
        let column: [[f32; 4]; 4] = std::array::from_fn(|i| {
            let p: [f32; 3] = std::array::from_fn(|k| (0..4).map(|n| up[n] * r[24 + 4 * (4 * i + n) + k]).sum());
            std::array::from_fn(|k| r[k] * p[0] + r[4 + k] * p[1] + r[8 + k] * p[2] + r[12 + k])
        });
        std::array::from_fn(|i| {
            let at: [f32; 4] = std::array::from_fn(|k| (0..4).map(|n| across[i][n] * column[n][k]).sum());
            beyond(std::array::from_fn(|k| at[k] + lift[k] * low)) & beyond(std::array::from_fn(|k| at[k] + lift[k] * high))
        })
    });
    let mut seen = 0;
    for j in 0..CELLS { for i in 0..CELLS {
        if grid[j][i] & grid[j][i + 1] & grid[j + 1][i] & grid[j + 1][i + 1] == 0 { seen |= 1 << (CELLS * j + i); }
    } }
    seen
}

/// All bits = draw the tile whole.
/// # Safety
/// `record` = a globe::TileRecord (96 numbers), `lift` = 4 numbers.
#[no_mangle]
pub unsafe extern "C" fn view_cells(level: i32, record: *const [f32; 96], lift: *const [f32; 4], low: f32, high: f32) -> u64 {
    if level < FIRST_LEVEL { u64::MAX } else { cells(&*record, &*lift, low, high) }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A flat tile, its patch the plain square 0..1 (x east, y north, z up), seen through `m`, column by column.
    fn tile(m: [f32; 16]) -> [f32; 96] {
        let mut r = [0.0; 96];
        r[..16].copy_from_slice(&m);
        r[17] = 1.0;
        for i in 0..4 { for n in 0..4 { r[24 + 4 * (4 * i + n)] = i as f32 / 3.0; r[25 + 4 * (4 * i + n)] = n as f32 / 3.0; } }
        r
    }
    /// Straight down on the square around (x, y) that reaches `half` to every side.
    fn down(x: f32, y: f32, half: f32) -> [f32; 16] {
        [1.0 / half, 0.0, 0.0, 0.0,  0.0, -1.0 / half, 0.0, 0.0,  0.0, 0.0, 0.0, 0.0,  -x / half, y / half, 0.0, 1.0]
    }
    /// From (x, y), `high` above the ground, level towards the north, 45 degrees to each side.
    fn north(x: f32, y: f32, high: f32) -> [f32; 16] {
        [1.0, 0.0, 0.0, 0.0,  0.0, 0.0, 0.0, 1.0,  0.0, -1.0, 0.0, 0.0,  -x, high, 0.0, -y]
    }
    const NONE: [f32; 4] = [0.0; 4];
    fn bit(x: f32, y: f32) -> u64 { let c = |v: f32| ((v + RIM) * 6.4) as usize; 1 << (8 * c(y) + c(x)) }

    #[test] fn a_tile_in_the_middle_of_the_picture_is_whole() { assert_eq!(cells(&tile(down(0.5, 0.5, 2.0)), &NONE, 0.0, 0.0), u64::MAX); }
    #[test] fn a_tile_beside_the_picture_is_left_out() { assert_eq!(cells(&tile(down(5.0, 0.5, 1.0)), &NONE, 0.0, 0.0), 0); }
    #[test] fn a_close_look_keeps_the_cells_around_it() {
        let seen = cells(&tile(down(0.2, 0.8, 0.01)), &NONE, 0.0, 0.0);
        assert!(seen & bit(0.2, 0.8) != 0 && seen.count_ones() <= 4, "{seen:x}");
    }
    #[test] fn what_is_behind_the_camera_is_left_out() {
        let seen = cells(&tile(north(0.5, 0.5, 0.05)), &NONE, 0.0, 0.0);
        assert!(seen & bit(0.5, 0.95) != 0);
        assert_eq!(seen & (bit(0.5, 0.1) | bit(0.1, 0.1) | bit(0.95, 0.55)), 0, "{seen:x}");
    }
    #[test] fn nothing_that_is_seen_is_ever_left_out() {
        let lift = [0.0, -0.1, 0.0, 0.0];   // a street 0.1 above the ground at height 1
        for n in 0..400 {
            let f = |k: usize| ((n * k) % 101) as f32 / 101.0;
            let m = if n % 2 == 0 { north(f(37) * 1.4 - 0.2, f(59) * 1.4 - 0.4, 0.01 + f(23) * 0.3) } else { down(f(37), f(59), 0.02 + f(23)) };
            let seen = cells(&tile(m), &lift, 0.0, 1.0);
            for i in 0..60 { for j in 0..60 { for h in [0.0, 0.5, 1.0] {
                let (x, y) = (i as f32 / 60.0, j as f32 / 60.0);
                let c: [f32; 4] = std::array::from_fn(|k| m[k] * x + m[4 + k] * y + m[12 + k] + lift[k] * h);
                if c[3] > 0.0 && c[0].abs() <= c[3] && c[1].abs() <= c[3] { assert!(seen & bit(x, y) != 0, "{n} {x} {y} {h}"); }
            } } }
        }
    }
    #[test] fn far_out_levels_are_drawn_whole() {
        let r = tile(down(5.0, 0.5, 1.0));
        assert_eq!(unsafe { (view_cells(11, &r, &NONE, 0.0, 0.0), view_cells(12, &r, &NONE, 0.0, 0.0)) }, (u64::MAX, 0));
    }
}
