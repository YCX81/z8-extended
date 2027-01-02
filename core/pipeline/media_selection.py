# SPDX-License-Identifier: GPL-3.0-only
"""Build selection for Live Photo, S&Q and FilmSim's shared service consumers."""
from pathlib import Path


# The LUT dial can run before optional video handlers. If no video handler is
# linked, the entry in input.S replays the displaced instruction and resumes
# stock (or the other adapter that was already installed at the site).
_TILE_REPLAY = {
    'sq_imenu_enable_entry': 'z8_input_enable_stock',
    'sq_imenu_tile0_entry': 'sq_imenu_tile0_chain',
    'sq_imenu_banner_entry': 'z8_input_banner_stock',
    'sq_imenu_activate_entry': 'z8_input_activate_stock',
    'sq_imenu_release_entry': 'z8_input_release_stock',
    'sq_g1_banner_text_entry': 'z8_input_grid_stock',
}
_KEY_CONSUMERS = ('sq-video', 'face-priority', 'filmsim-hdf', 'bird-af')


def hook_targets(plan: dict, links: dict[str, str]) -> dict[str, str]:
    """Replace only the final hop of a chain whose native provider is missing."""
    enabled = plan['enabled_modules']
    replay = {}
    if 'sq-video' not in enabled:
        replay.update(_TILE_REPLAY)
    if 'face-priority' not in enabled:
        replay['fp_f2_focus_text_entry'] = 'z8_input_button_stock'
        replay['z8_fp_plane3_box_entry'] = 'z8_plane3_box_stock'
    if not any(mid in enabled for mid in _KEY_CONSUMERS):
        # Both key wrappers have stored the modified words at [x21] already.
        replay['sq_key_hook_entry'] = 'sq_key_hook_resume'
    if 'live-photo' not in enabled:
        replay.update(live_shutter_prepare_entry='live_stock_shutter_prepare',
                      live_shutter_fire_entry='live_stock_shutter_fire')
    return {name: replay.get(next_entry, next_entry) for name, next_entry in links.items()}


def keep_object(name: str, plan: dict) -> bool:
    """The NEON scaler has a historical filmsim_ prefix but belongs to Live Photo."""
    name = Path(name).name
    enabled = plan['enabled_modules']
    if name.startswith(('live_', 'filmsim_19-', 'v71nf_ext_pair_journal.')):
        return 'live-photo' in enabled
    if name.startswith('filmsim_'):
        return 'filmsim-hdf' in enabled
    if name.startswith('photo_'):
        return 'photo-pipeline' in plan['core_services']
    if name.startswith('v71nf_ext_sq_'):
        return 'sq-video' in enabled
    return True


def keep_hook(name: str, plan: dict) -> bool:
    enabled = plan['enabled_modules']
    pipeline = 'photo-pipeline' in plan.get('core_services', ())
    if name == 'live_irq_entry':
        return 'live-photo' in enabled or 'face-priority' in enabled
    if name in ('live_closed_entry', 'z8_dcf_open', 'z8_dcf_finalize', 'z8_dcf_event'):
        return pipeline or 'live-photo' in enabled or 'af-runtime' in plan['core_services']
    if name == 'z8_np_hook_resize':
        # Live observes confirmed exposures even without image processing.
        return pipeline or 'live-photo' in enabled
    if name == 'z8_np_mn_inject_stub':
        return 'filmsim-hdf' in enabled
    if name.startswith('z8_np_'):
        return pipeline
    if name in ('live_w5_bringup_entry', 'live_layout_switch_wrap', 'live_movs_alloc_wrap',
                'live_prores_bringup_entry', 'live_subpool_carve_wrap', 'live_pb_arbiter_exit_wrap'):
        return pipeline or 'live-photo' in enabled
    if name in ('live_shutter_prepare_entry', 'live_shutter_fire_entry'):
        return 'live-photo' in enabled or 'burst-precapture' in enabled
    if name.startswith('live_') and name != 'live_ui_menu_text':
        return 'live-photo' in enabled
    if name == 'sq_key_hook_entry':
        return any(mid in enabled for mid in (*_KEY_CONSUMERS, 'lut-dial'))
    if name in ('sq_bmp_desc_entry', 'sq_bmp_ptr_entry'):
        return 'sq-video' in enabled or 'face-priority' in enabled or 'lut-dial' in enabled
    if name in _TILE_REPLAY:
        return 'sq-video' in enabled or 'lut-dial' in enabled
    if name == 'fp_f2_focus_text_entry':
        return 'face-priority' in enabled or 'lut-dial' in enabled
    if name.startswith('sq_'):
        return 'sq-video' in enabled
    return True


def stub_sources(root: Path, plan: dict) -> list[Path]:
    directory = root / 'core/runtime/media'
    return [directory / filename for mod, filename in (
        ('live-photo', 'no_live.c'),
        ('photo-pipeline', 'no_filmsim.c'),
        ('sq-video', 'no_sq.c'),
    ) if mod not in (*plan['enabled_modules'], *plan['core_services'])]
