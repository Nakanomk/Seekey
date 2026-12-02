use std::sync::Arc;

use arrayvec::ArrayVec;
use smithay::reexports::wayland_server::backend::GlobalId;
use smithay::reexports::wayland_server::protocol::wl_surface::WlSurface;
use smithay::reexports::wayland_server::{
    Client, DataInit, Dispatch, DisplayHandle, GlobalDispatch, New, Resource,
};
use smithay::wayland::compositor::{with_states, Cacheable};

use super::raw::seekey_stacklife::v1::server::seekey_stacklife_manager_v1::{
    Request, SeekeyStacklifeManagerV1,
};
use crate::niri::{ClientState, State};

const MAX_BUBBLES: usize = 20;
const RECORD_WORDS: usize = 10;
const RECORD_BYTES: usize = RECORD_WORDS * 4;
// Bound both texture work and arithmetic on client-supplied logical coordinates. The renderer
// still clips to the actual surface; a partially visible bubble can have a negative origin.
const MAX_COORD: i32 = 32_768;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Bubble {
    pub x: i32,
    pub y: i32,
    pub w: i32,
    pub h: i32,
    pub radius: i32,
    pub tint: u32,
    pub wash: u32,
    pub dark: bool,
    pub tinted: bool,
    pub opacity: u16,
    pub solid: u32,
}

fn parse(bytes: &[u8]) -> Option<ArrayVec<Bubble, MAX_BUBBLES>> {
    if bytes.len() > MAX_BUBBLES * RECORD_BYTES || bytes.len() % RECORD_BYTES != 0 {
        return None;
    }

    let mut result = ArrayVec::new();
    for record in bytes.chunks_exact(RECORD_BYTES) {
        // Wayland arrays use native byte order and need not be aligned for u32.
        let words: [u32; RECORD_WORDS] = std::array::from_fn(|i| {
            let off = 4 * i;
            u32::from_ne_bytes(record[off..off + 4].try_into().unwrap())
        });
        let [x, y, w, h, radius, tint, wash, flags, opacity, solid] = words;
        let (x, y, w, h, radius) = (x as i32, y as i32, w as i32, h as i32, radius as i32);
        if !(-MAX_COORD..=MAX_COORD).contains(&x)
            || !(-MAX_COORD..=MAX_COORD).contains(&y)
            || !(1..=MAX_COORD).contains(&w)
            || !(1..=MAX_COORD).contains(&h)
            || !(0..=MAX_COORD).contains(&radius)
            || flags > 3
        {
            return None;
        }
        result.push(Bubble {
            x,
            y,
            w,
            h,
            radius,
            tint,
            wash: wash | 0xff,
            dark: flags & 1 != 0,
            tinted: flags & 2 != 0,
            opacity: u16::try_from(opacity).ok()?,
            solid,
        });
    }
    Some(result)
}

// Use Smithay's transaction cache, not a callback that reads the latest pending request:
// blocked commits and synchronized subsurfaces must publish their own snapshots, in order.
#[derive(Clone, Default)]
struct BubbleState(Arc<[Bubble]>);

impl Cacheable for BubbleState {
    fn commit(&mut self, _dh: &DisplayHandle) -> Self {
        self.clone()
    }

    fn merge_into(self, into: &mut Self, _dh: &DisplayHandle) {
        *into = self;
    }
}

pub fn bubbles(surface: &WlSurface) -> Arc<[Bubble]> {
    with_states(surface, |states| {
        states.cached_state.get::<BubbleState>().current().0.clone()
    })
}

pub fn register(display: &DisplayHandle) -> GlobalId {
    display.create_global::<State, SeekeyStacklifeManagerV1, _>(1, ())
}

impl GlobalDispatch<SeekeyStacklifeManagerV1, ()> for State {
    fn bind(
        _state: &mut Self,
        _dh: &DisplayHandle,
        _client: &Client,
        manager: New<SeekeyStacklifeManagerV1>,
        _data: &(),
        data_init: &mut DataInit<'_, Self>,
    ) {
        data_init.init(manager, ());
    }

    fn can_view(client: Client, _data: &()) -> bool {
        client.get_data::<ClientState>().is_some_and(|s| !s.restricted)
    }
}

impl Dispatch<SeekeyStacklifeManagerV1, ()> for State {
    fn request(
        _state: &mut Self,
        _client: &Client,
        _manager: &SeekeyStacklifeManagerV1,
        request: <SeekeyStacklifeManagerV1 as Resource>::Request,
        _data: &(),
        _dh: &DisplayHandle,
        _data_init: &mut DataInit<'_, Self>,
    ) {
        match request {
            Request::Destroy => (),
            Request::SetBubbles { surface, bubbles } => {
                // Invalid lists are ignored atomically, leaving even the pending state alone.
                let Some(parsed) = parse(&bubbles) else {
                    return;
                };
                with_states(&surface, |states| {
                    let mut cache = states.cached_state.get::<BubbleState>();
                    if cache.pending().0.as_ref() == parsed.as_slice() {
                        return;
                    }
                    cache.pending().0 = if cache.current().0.as_ref() == parsed.as_slice() {
                        cache.current().0.clone()
                    } else {
                        Arc::from(parsed.as_slice())
                    };
                });
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const WORDS: [u32; RECORD_WORDS] = [
        (-9i32) as u32, 7, 60, 24, 12, 0x210187ab, 0x9028ff00, 1, 65535, 0xf024618e,
    ];

    fn bytes(words: [u32; RECORD_WORDS]) -> Vec<u8> {
        words.into_iter().flat_map(u32::to_ne_bytes).collect()
    }

    #[test]
    fn decodes_signed_geometry_and_color_roles() {
        let data = bytes(WORDS);
        let bubble = parse(&data).unwrap()[0];
        assert_eq!(
            (bubble.x, bubble.y, bubble.w, bubble.h, bubble.radius),
            (-9, 7, 60, 24, 12)
        );
        assert_eq!((bubble.tint, bubble.wash), (0x210187ab, 0x9028ffff));
        assert!(bubble.dark);
        assert_eq!(bubble.opacity, u16::MAX);
        assert_eq!(bubble.solid, 0xf024618e);
        assert!(parse(&[]).unwrap().is_empty());
        assert_eq!(parse(&data.repeat(MAX_BUBBLES)).unwrap().len(), MAX_BUBBLES);
    }

    #[test]
    fn distinguishes_transparent_black_from_unspecified_tint() {
        let mut words = WORDS;
        words[5] = 0;
        for flags in 0..=3 {
            words[7] = flags;
            let bubble = parse(&bytes(words)).unwrap()[0];
            assert_eq!(bubble.tint, 0);
            assert_eq!(bubble.dark, matches!(flags, 1 | 3));
            assert_eq!(bubble.tinted, matches!(flags, 2 | 3));
        }
    }

    #[test]
    fn rejects_whole_invalid_list() {
        let data = bytes(WORDS);
        assert!(parse(&data[1..]).is_none());
        assert!(parse(&data[..9 * 4]).is_none());
        assert!(parse(&data.repeat(MAX_BUBBLES + 1)).is_none());
        for (i, value) in [
            (0, i32::MIN as u32),
            (1, i32::MAX as u32),
            (2, 0),
            (3, 32769),
            (4, u32::MAX),
            (7, 4),
            (8, 65536),
        ] {
            let mut invalid = WORDS;
            invalid[i] = value;
            let mut list = data.clone();
            list.extend(bytes(invalid));
            assert!(parse(&list).is_none());
        }
    }
}
