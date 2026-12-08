"""Decode audited native data from the pinned Future of War installation."""

import argparse
import hashlib
from pathlib import Path
import re
import struct


ROOT = Path(__file__).resolve().parents[2]
DEFAULT_EXE = Path(r"C:\Games\Dark Reign\dkreign.exe")
EXPECTED_SHA256 = "b85498ce12fdddd80f0ee7473630e8afd5e5d14682273f49a7d5490cea72acef"
PACKED_SIZE = 1_798_928
# The GOG "1.4 hotfix" build ships the same image unpacked. Its data ranges are
# byte-identical to the decoded packed sections, so both inputs give the same output.
GOG_HOTFIX_SHA256 = "0a4cb66129108d625a54eaba641210090dc842162816ea935ea7e37da3c50361"
GOG_HOTFIX_SIZE = 3_852_288
GOG_IMAGE_BASE = 0x00401000
GOG_RAW_START = 0x400
GOG_RAW_END = 0x3A9600
PACKED_SECTIONS = (
    (0, 0x00401000, 0x1B0200, "48cda468fc2a38f3ed4a2e2e3455ceb486895c72e1e8aa94667d448060a51c55"),
    (1, 0x005B2000, 0xF600, "d8a23c18083c9ba7724eb4681c27a904b975b02a2e4a32ea0f49505e9fd41bab"),
    (2, 0x005C2000, 0x51200, "a488b676cde97b46ee69997bdde140ab04a7eccd6dd3c2001be4efa8fe472dc4"),
    (4, 0x0076A000, 0x4EC00, "2ff85a6afac7682edb32d5145f9214c3b7514e6a26974ddce93ff42fcbc55a96"),
)


def decode_stream(data, offset, expected_size):
    if offset < 0 or offset + 5 > len(data):
        raise ValueError(f"Truncated packed stream header at {offset:#x}")
    size, count = struct.unpack_from("<IB", data, offset)
    if size != expected_size:
        raise ValueError(f"Unexpected decoded size at {offset:#x}: {size:#x}, expected {expected_size:#x}")
    cursor = (offset + 5) * 8

    def read_bits(width):
        nonlocal cursor
        byte, shift = divmod(cursor, 8)
        cursor += width
        if cursor > len(data) * 8:
            raise ValueError(f"Truncated packed stream at {offset:#x}")
        value = data[byte]
        if shift + width > 8:
            value |= data[byte + 1] << 8
        return (value >> shift) & ((1 << width) - 1)

    if not count:
        decoded = bytes((read_bits(8),)) * size
    else:
        children = [read_bits(9) for _ in range(2 * count)]
        for index, child in enumerate(children):
            if child >= 256 + index // 2:
                raise ValueError(f"Invalid packed tree at {offset:#x}")
        decoded = bytearray(size)
        for index in range(size):
            node = count - 1
            while True:
                child = children[2 * node + read_bits(1)]
                if child < 256:
                    decoded[index] = child
                    break
                node = child - 256
    next_offset = (cursor + 31) // 32 * 4
    if next_offset > len(data):
        raise ValueError(f"Truncated packed stream padding at {offset:#x}")
    return bytes(decoded), next_offset


class PinnedPeImage:
    """Preferred-base section data; never maps or executes the legacy image."""

    def __init__(self, path=DEFAULT_EXE):
        path = Path(path)
        if not path.is_file():
            raise FileNotFoundError(
                f"Pinned Future of War executable not found: {path}. "
                "Pass --input <path-to-dkreign.exe>."
            )
        with path.open("rb") as stream:
            packed = stream.read(GOG_HOTFIX_SIZE + 1)
        if len(packed) > max(PACKED_SIZE, GOG_HOTFIX_SIZE):
            raise ValueError(f"Executable exceeds the pinned Future of War size: {path}")
        digest = hashlib.sha256(packed).hexdigest()
        if digest == GOG_HOTFIX_SHA256:
            self._load_gog_hotfix(packed)
            return
        if digest != EXPECTED_SHA256:
            raise ValueError(
                f"Executable SHA-256 mismatch for {path}: got {digest}, expected {EXPECTED_SHA256} "
                f"(packed) or {GOG_HOTFIX_SHA256} (GOG 1.4 hotfix)."
            )
        overlay = 0x3400
        if struct.unpack_from("<4I", packed, overlay) != (0x04181996, 4, 0xD8B30, 0x103A0):
            raise ValueError("Unexpected Future of War packed overlay header")
        # The record's first DWORD selects the PE section. The second is not
        # needed to reconstruct its preferred-base data.
        records = tuple(struct.iter_unpack("<2I", packed[overlay + 16:overlay + 48]))
        if tuple(index for index, _ in records) != tuple(section[0] for section in PACKED_SECTIONS):
            raise ValueError("Unexpected Future of War packed section order")
        cursor = overlay + 48
        self.data = bytearray()
        self.sections = []
        for _, va, size, expected_hash in PACKED_SECTIONS:
            decoded, cursor = decode_stream(packed, cursor, size)
            if hashlib.sha256(decoded).hexdigest() != expected_hash:
                raise ValueError(f"Decoded section SHA-256 mismatch at {va:#010x}")
            self.sections.append((va, va + size, len(self.data), size))
            self.data.extend(decoded)
        _, cursor = decode_stream(packed, cursor, 0x103A0)  # Validate only; do not apply fixups.
        if cursor != len(packed):
            raise ValueError(f"Unexpected trailing packed data at {cursor:#x}")

    def _load_gog_hotfix(self, image):
        # One raw section holds every range; each virtual tail is zero-filled. The first
        # range is x86 code, which differs from the packed build and is never read here.
        self.data = bytearray()
        self.sections = []
        for index, va, size, expected_hash in PACKED_SECTIONS:
            if index == 0:
                self.sections.append((va, va, len(self.data), 0))
                continue
            offset = GOG_RAW_START + va - GOG_IMAGE_BASE
            raw = image[offset:offset + max(0, min(size, GOG_RAW_END - offset))]
            section = raw + bytes(size - len(raw))
            if hashlib.sha256(section).hexdigest() != expected_hash:
                raise ValueError(f"GOG data section SHA-256 mismatch at {va:#010x}")
            self.sections.append((va, va + size, len(self.data), size))
            self.data.extend(section)


TABLES = (
    ("geom_cosines", 0x005DA270, 1024, "float"),
    ("crc32_table", 0x005C89A8, 256, "std::uint32_t"),
    ("team_palette_rows", 0x005C2068, 9, "int"),
    ("igi_viewport_bounds", 0x005F4430, 4, "int"),
    ("font_clip_rect", 0x005DEBB0, 4, "int"),
)
RADAR_VA = 0x005B23C0
RADAR_LAYOUT = "<4d3f4xd"
TEXT_TABLES = (
    ("scenario_directories", 0x005B20C8, 4, 13),
    ("igi_key_text", 0x005C933C, 1, 1048),
    ("path_separators", 0x005D4730, 3, 4),
    ("log_category_text", 0x005D6520, 1, 172),
    ("create_room_popup_text", 0x0060982C, 1, 0x1A0),
    ("create_game_popup_text", 0x00609A44, 1, 0x1A0),
    ("game_password_popup_text", 0x0060A034, 1, 0x128),
    ("room_password_popup_text", 0x0060A1F0, 1, 0x128),
    ("join_room_progress_text", 0x0060A394, 1, 0x7C),
    ("join_room_prompted_progress_text", 0x0060A318, 1, 0x7C),
    ("update_accept_art_names", 0x00601E3C, 1, 0x40),
    ("update_cancel_art_names", 0x00601E88, 1, 0x40),
)
STRING_GRIDS = (
    ("month_names", 0x005D4464, 13, 12, 12),
    ("weekday_names", 0x005D4500, 7, 12, 12),
    ("short_month_names", 0x005D4574, 12, 4, 4),
    ("terrain_path_parts", 0x005C6674, 2, 0x3C, 0x30),
    ("handicap_labels", 0x00605180, 21, 8, 8),
    ("debrief_column_keys", 0x0060E2E0, 8, 12, 12),
    ("browser_blank_fields", 0x0060DA5C, 3, 4, 4),
    ("shell_theme_names", 0x0060EC00, 3, 12, 12),
    ("redwin_widget_art_names", 0x0060F118, 4, 8, 8),
    ("editor_font_defaults", 0x005FD5B8, 4, 24, 24),
    ("menu_font_defaults", 0x00601A54, 12, 24, 24),
    ("scenario_tech_descriptions", 0x00607E6C, 6, 52, 52),
    ("selected_tech_descriptions", 0x00607FA8, 6, 52, 52),
    ("unavailable_side_messages", 0x006074D4, 4, 96, 96),
    ("lobby_team_names", 0x00606FE8, 8, 24, 24),
    ("lobby_open_slot_choices", 0x00604750, 4, 36, 36),
    ("lobby_occupied_slot_choices", 0x006047FC, 12, 36, 36),
    ("net_checksum_formats", 0x00610028, 31, 32, 32),
    ("editor_team_button_text", 0x00601658, 9, 60, 60),
    ("lobby_team_dropdown_labels", 0x00604FA4, 8, 24, 24),
    ("lobby_alliance_button_text", 0x00605074, 3, 84, 84),
    ("shell_mission_buttons", 0x0060DDE4, 11, 12, 12),
    ("shell_campaign_left_keys", 0x0060E734, 7, 16, 16),
    ("shell_campaign_right_keys", 0x0060E7A4, 7, 12, 12),
    ("shell_font_defaults", 0x0060EA78, 18, 20, 20),
    ("shell_font_keys_short", 0x0060C878, 11, 12, 12),
    ("shell_font_keys_long", 0x0060C900, 7, 16, 16),
)
POINTER_TABLES = (
    ("igi_key_names", 0x005C9250, 58, "<I", "const char*"),
    ("log_categories", 0x005D64B8, 13, "<II", "LogCategory"),
    ("igi_bitmap_records", 0x005D076C, 29, "<IHHi", "IgiBitmapRecord"),
    ("save_types", 0x005ED740, 154, "<4I", "SaveType"),
    ("production_priorities", 0x005D7390, 4, "<I", "const char*"),
    ("order_names", 0x005FBC48, 72, "<I", "const char*"),
    ("shell_labels", 0x0060C5D8, 65, "<I", "const char*"),
    ("waypoint_actions", 0x005F6930, 2, "<I", "const char*"),
    ("waypoint_directions", 0x005F6938, 4, "<I", "const char*"),
    ("trail_directions", 0x005F6948, 2, "<I", "const char*"),
)
READ_ONLY_VALUES = (
    ("terrain_one", 0x005B2058, "<f"),
    ("terrain_distance_epsilon", 0x005B2064, "<f"),
    ("terrain_shade_factor", 0x005B2070, "<f"),
    ("terrain_interpolation_numerator", 0x005B2090, "<d"),
    ("terrain_light_azimuth", 0x005B2098, "<d"),
    ("terrain_light_elevation", 0x005B20A0, "<d"),
    ("terrain_shade_negative_angle", 0x005B20A8, "<d"),
    ("terrain_shade_inner_angle", 0x005B20B0, "<d"),
    ("terrain_shade_outer_angle", 0x005B20B8, "<d"),
    ("terrain_altitude_factor", 0x005B20C4, "<f"),
    ("shock_wave_three_half_pi", 0x005B21C0, "<d"),
    ("shock_wave_half_pi", 0x005B21C8, "<d"),
    ("shock_wave_pi", 0x005B21D0, "<d"),
    ("shock_wave_min_radius", 0x005B21D8, "<f"),
    ("shock_wave_min_lifetime", 0x005B21DC, "<f"),
    ("shock_wave_max_lifetime", 0x005B21E0, "<f"),
    ("shock_wave_min_scale", 0x005B21E4, "<f"),
    ("shock_wave_max_scale", 0x005B21E8, "<f"),
    ("shock_wave_radius_slope", 0x005B21F0, "<d"),
    ("shock_wave_radius_bias", 0x005B21F8, "<d"),
    ("shock_wave_rounding", 0x005B2200, "<d"),
    ("shock_wave_one_third", 0x005B2208, "<d"),
    ("shock_wave_one", 0x005B2210, "<d"),
    ("plasma_log_base", 0x005B2228, "<d"),
    ("vortex_center", 0x005B2308, "<f"),
    ("vortex_growth_bias", 0x005B2310, "<f"),
    ("vortex_pi", 0x005B2318, "<d"),
    ("vortex_angle_unit", 0x005B2320, "<f"),
    ("vortex_speed_factor", 0x005B2324, "<f"),
    ("vortex_maximum", 0x005B2328, "<f"),
    ("vortex_duration_bias", 0x005B232C, "<f"),
    ("vortex_growth_duration", 0x005B2330, "<f"),
    ("vortex_growth_rate", 0x005B2334, "<f"),
    ("vortex_shrink_rate", 0x005B2338, "<f"),
    ("vortex_tile_reciprocal", 0x005B233C, "<f"),
    ("vortex_tile_offset", 0x005B2340, "<f"),
    ("vortex_radius_factor", 0x005B2344, "<f"),
    ("vortex_unit_inverse", 0x005B2348, "<d"),
    ("vortex_negative_center", 0x005B2350, "<d"),
    ("vortex_positive_center", 0x005B2358, "<d"),
    ("vortex_fixed_scale", 0x005B2360, "<d"),
    ("save_seconds_per_tick", 0x005B2368, "<f"),
    ("phase_effect_radius_factor", 0x005B2370, "<d"),
    ("phase_effect_rounding", 0x005B2378, "<d"),
    ("unit_angle_scale", 0x005B2380, "<f"),
    ("terrain_default_normal", 0x005C4C60, "<3f"),
    ("editor_frame_colors", 0x005FD2A0, "<13B"),
    ("editor_team_relations", 0x005FD2B0, "<3i"),
    ("shell_mission_geometry", 0x0060C708, "<24I"),
    ("shell_layout_defaults", 0x0060BFDC, "<141i"),
    ("igi_speed_button_geometry", 0x005D08D0, "<6B"),
    ("igi_timing_marker_direction", 0x005D08C8, "<i"),
    ("text_edit_color", 0x005E6C20, "<B"),
    ("lobby_frame_colors", 0x00601A18, "<12B"),
)
MUTABLE_VALUES = (
    ("missing_real_initial", 0x005B2138, "<d"),
    ("basic_scale_initial", 0x005B227C, "<f"),
    ("path_neighbor_offsets_initial", 0x005C3600, "<16i"),
    ("search_min_cost_initial", 0x005C3644, "<I"),
    ("search_min_score_initial", 0x005C364C, "<I"),
    ("shade_offsets_initial", 0x005C4C40, "<8i"),
    ("shade_triangles_initial", 0x005C4C70, "<18i"),
    ("previous_speed_initial", 0x005C54D4, "<i"),
    ("animation_delay_initial", 0x005C9B3C, "<i"),
    ("animations_on_screen_initial", 0x005C9B40, "<i"),
    ("fog_enabled_initial", 0x005C9EA4, "<B"),
    ("shroud_enabled_initial", 0x005C9EA8, "<B"),
    ("fog_forward_rays_initial", 0x005C9EB0, "<800I"),
    ("fog_forward_steps_initial", 0x005CAB30, "<2265H"),
    ("fog_reverse_rays_initial", 0x005CBCE8, "<800I"),
    ("fog_reverse_steps_initial", 0x005CC968, "<2001H"),
    ("pack_magic_initial", 0x005CF654, "<I"),
    ("cached_view_x_initial", 0x005D3E10, "<i"),
    ("cached_view_right_initial", 0x005D3E14, "<i"),
    ("view_redraw_initial", 0x005D3E2C, "<i"),
    ("map_animation_count_initial", 0x005D3E34, "<i"),
    ("map_animation_delay_initial", 0x005D3E38, "<i"),
    ("map_animation_enabled_initial", 0x005D3E3C, "<i"),
    ("scratch_bitmap_dimensions", 0x005D3E44, "<3i"),
    ("map_draw_costs", 0x005D3E50, "<5i"),
    ("movement_footprints", 0x005D4D50, "<1800B"),
    ("movement_sample_shape", 0x005D5458, "<16B"),
    ("movement_sample_orientation", 0x005D5468, "<16B"),
    ("movement_sample_transform", 0x005D5478, "<12B"),
    ("movement_detour_routes", 0x005D5488, "<256B"),
    ("tactical_retaliation_range", 0x005D961C, "<i"),
    ("rapid_defense_range_initial", 0x005D9620, "<i"),
    ("shock_wave_initial_frames", 0x005DA010, "<16i"),
    ("blip_last_x_initial", 0x005DB27C, "<i"),
    ("blip_last_y_initial", 0x005DB280, "<i"),
    ("ai_selected_team_initial", 0x005E0E44, "<i"),
    ("objective_flag_masks", 0x005EA3B0, "<8i"),
    ("forces_iteration_team_initial", 0x005EB7F0, "<i"),
    ("cursor_background_dimensions", 0x005F45F4, "<3i"),
    ("business_cursor_initial", 0x005FA908, "<2i"),
    ("menu_player_colors", 0x00602418, "<18i"),
    ("menu_transfer_progress_initial", 0x00602488, "<i"),
    ("training_mission_base_initial", 0x0060C770, "<i"),
    ("credits_height_initial", 0x0060C788, "<i"),
    ("menu_resource_colors", 0x00602468, "<5i"),
    ("scrollbar_width_initial", 0x0060F084, "<i"),
    ("scrollbar_height_initial", 0x0060F088, "<i"),
    ("net_empty_slot_initial", 0x006109E8, "<16B"),
    ("net_initial_rules", 0x00610AD0, "<124B"),
    ("net_discovery_result_initial", 0x00610B4C, "<i"),
    ("net_player_search_result_initial", 0x00610B50, "<i"),
    ("menu_string_quantum_initial", 0x00612798, "<I"),
    ("menu_frame_colors", 0x00612D28, "<16B"),
    ("menu_popup_results", 0x006130E0, "<5i"),
    ("phong_shade_initial", 0x007A8780, "<65536B"),
)
HEADER = ROOT / "src/re/dk_data.h"
OUTPUT = ROOT / "src/re/dk_data.cpp"

def pinned_bytes(image, va, size):
    for start, end, offset, raw_size in image.sections:
        if start <= va and va + size <= min(end, start + raw_size):
            begin = offset + va - start
            return image.data[begin:begin + size]
    raise ValueError(f"Range at {va:#010x} is not fully backed by the pinned PE")


def byte_literal(value):
    return '"' + "".join(f"\\x{byte:02X}" for byte in value) + '"'


def table_words(image, va, count):
    return struct.unpack(f"<{count}I", pinned_bytes(image, va, count * 4))


def pinned_string(image, va):
    for lower, upper, offset, _ in image.sections[1:]:
        if lower <= va < upper:
            begin = offset + va - lower
            return image.data[begin:image.data.index(0, begin, offset + upper - lower)]
    raise ValueError(f"String is outside of the pinned data sections: {va:#010x}")


def pointer_rows(image, va, count, layout):
    return tuple(struct.iter_unpack(layout, pinned_bytes(image, va, count * struct.calcsize(layout))))


def declared_strings():
    return {int(name, 16) for name in re.findall(
        r"^extern const char str_([0-9A-F]{8})\[\];$", HEADER.read_text(encoding="utf-8"), re.M)}


def array_declaration(name, value_type, count):
    return f"constinit const std::array<{value_type}, {count}> {name} ="


def emit_arrays(output, image):
    for name, va, count, value_type in TABLES:
        words = table_words(image, va, count)
        declaration = array_declaration(name, value_type, count)
        output.append("")
        if value_type == "float":
            output.append(f"{declaration} std::bit_cast<std::array<float, {count}>>(")
            output.append(f"    std::array<std::uint32_t, {count}>{{")
            value_type, indent, end = "std::uint32_t", "        ", "    });"
        else:
            output.append(f"{declaration} {{")
            indent, end = "    ", "};"
        values = (str(word if word < 2**31 else word - 2**32) if value_type == "int"
                  else f"0x{word:08X}U" for word in words)
        values = list(values)
        for index in range(0, count, 8):
            output.append(indent + ", ".join(values[index:index + 8]) + ",")
        output.append(end)

    def chars(data):
        return ", ".join(str(byte) if byte < 128 else f"static_cast<char>({byte})" for byte in data)

    for name, va, count, width in TEXT_TABLES:
        data = pinned_bytes(image, va, count * width)
        value_type, length = (f"std::array<char, {width}>", count) if count > 1 else ("char", width)
        output.extend(["", f"{array_declaration(name, value_type, length)} {{{{"])
        if count > 1:
            for index in range(0, len(data), width):
                output.append("    {" + chars(data[index:index + width]) + "},")
        else:
            for index in range(0, len(data), 24):
                output.append("    " + chars(data[index:index + 24]) + ",")
        output.append("}};")
    for name, va, count, stride, width in STRING_GRIDS:
        output.extend(["", f"{array_declaration(name, f'std::array<char, {width}>', count)} {{{{"])
        for index in range(count):
            output.append("    {" + chars(pinned_bytes(image, va + index * stride, width)) + "},")
        output.append("}};")
    output.extend(["", "constinit const std::array<std::array<char, 48>, 10> editor_menu_button_art{{"])
    for va in (0x006013D0, 0x00601410, 0x00601450, 0x00601494, 0x006014D8,
               0x0060151C, 0x0060155C, 0x00601598, 0x006015D4, 0x00601614):
        output.append("    {" + chars(pinned_bytes(image, va, 48)) + "},")
    output.append("}};")


def emit_pointer_tables(output, image, strings):
    for name, va, count, layout, value_type in POINTER_TABLES:
        output.extend(["", f"{array_declaration(name, value_type, count)} {{{{"])
        for target, *fields in pointer_rows(image, va, count, layout):
            if target and target not in strings:
                raise ValueError(f"{name} refers to an undeclared string: {target:#010x}")
            pointer = f"str_{target:08X}" if target else "nullptr"
            row = "{" + ", ".join((pointer, *map(str, fields))) + "}" if fields else pointer
            output.append(f"    {row},")
        output.append("}};")


def mutable_value_type(layout):
    match = re.fullmatch(r"<(\d*)(B|H|i|I|f|d)", layout)
    if not match:
        raise ValueError(f"Unsupported engine state layout: {layout}")
    count = int(match[1]) if match[1] else 1
    scalar = {"B": "std::uint8_t", "H": "std::uint16_t", "i": "int", "I": "std::uint32_t",
              "f": "float", "d": "double"}[match[2]]
    return scalar, count


def emit_values(output, image, specs):
    for name, va, layout in specs:
        scalar, count = mutable_value_type(layout)
        values = struct.unpack(layout, pinned_bytes(image, va, struct.calcsize(layout)))
        if scalar in ("float", "double"):
            literals = [value.hex() + ("F" if scalar == "float" else "") for value in values]
        else:
            literals = [f"{value}U" if scalar == "std::uint32_t" else str(value) for value in values]
        if count == 1:
            output.append(f"constinit const {scalar} {name} = {literals[0]};")
        elif count > 8192 and sum(bool(value) for value in values) < count // 10:
            output.extend([f"{array_declaration(name, scalar, count)} [] {{",
                           f"    std::array<{scalar}, {count}> result{{}};"])
            for index, value in enumerate(values):
                if value:
                    output.append(f"    result[{index}] = {literals[index]};")
            output.extend(["    return result;", "}();"])
        else:
            output.append(f"{array_declaration(name, scalar, count)} {{")
            for index in range(0, count, 16):
                output.append("    " + ", ".join(literals[index:index + 16]) + ",")
            output.append("};")


def emit_read_only_values(output, image):
    rows = pointer_rows(image, 0x005C7B90, 2, "<4i")
    output.extend(["", "constinit const std::array<VideoRect, 2> fullscreen_blit_rects{{"])
    for fields in rows:
        output.append("    {" + ", ".join(map(str, fields)) + "},")
    output.append("}};")
    emit_values(output, image, READ_ONLY_VALUES)
    spinner, = struct.unpack("<I", pinned_bytes(image, 0x00613000, 4))
    emit_values(output, image, (("desktop_debug_spinner", spinner, "<4B"),))
    words = table_words(image, 0x005C3650, 10)
    output.extend(["constinit const std::array<std::uint32_t, 10> path_move_directions{",
                   "    " + ", ".join(f"{word}U" for word in words) + ",", "};"])
    points = pointer_rows(image, 0x005C3678, 36, "<2i")
    output.extend(["", "constinit const PATH_POINT path_debug_arrows[9][4]{"])
    for index in range(0, len(points), 4):
        row = ", ".join("{" + ", ".join(map(str, point)) + "}" for point in points[index:index + 4])
        output.append("    {" + row + "},")
    output.append("};")
    # Signed movement directions can reach the seven words preceding direction zero.
    # The first two were outside the initialized numeric table of the standalone image.
    steps = ((0, 0), (0, 0)) + pointer_rows(image, 0x005C35D8, 13, "<2i")
    output.extend(["", "constinit const PATH_POINT path_step_offsets[15]{"])
    output.extend(f"    {{{x}, {y}}}," for x, y in steps)
    output.append("};")
    directions = pointer_rows(image, 0x005C35E0, 16, "<2b")
    output.extend(["", "constinit const std::array<std::array<PathDirection, 8>, 2> path_neighbor_order{{"])
    for index in range(0, len(directions), 8):
        row = ", ".join("{" + ", ".join(map(str, pair)) + "}" for pair in directions[index:index + 8])
        output.append("    {{" + row + "}},")
    output.append("}};")
    root = pinned_bytes(image, 0x0060F068, 4)
    if root[-1]:
        raise ValueError("Expected a terminated CD root template")
    output.append(f"constinit const char cd_root_template[4] = {byte_literal(root[:-1])};")


def extract(exe_path=DEFAULT_EXE):
    image = PinnedPeImage(exe_path)
    output = [
        '// Generated by tools/research/extract_dk_data.py.',
        f'// Future of War packed input SHA-256: {EXPECTED_SHA256}',
        '#include "dk_data.h"',
        '#include "dk_structs.h"',
        "",
        "#include <bit>",
        "",
        "namespace dk::original_data {",
    ]
    emit_arrays(output, image)
    emit_read_only_values(output, image)
    radar = struct.unpack(RADAR_LAYOUT, pinned_bytes(image, RADAR_VA, struct.calcsize(RADAR_LAYOUT)))
    output.extend(["", "constinit const RadarConstants radar_constants{",
                   "    " + ", ".join(value.hex() + ("F" if 4 <= index <= 6 else "")
                                     for index, value in enumerate(radar)) + ",", "};", ""])
    emit_values(output, image, MUTABLE_VALUES)
    strings = declared_strings()
    output.append("")
    for va in sorted(strings):
        output.append(f"const char str_{va:08X}[] = {byte_literal(pinned_string(image, va))};")
    emit_pointer_tables(output, image, strings)

    output.extend(["", "} // namespace dk::original_data", ""])
    return "\n".join(output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", type=Path, default=DEFAULT_EXE,
                        help=f"Path to the pinned packed or GOG 1.4 hotfix dkreign.exe (default: {DEFAULT_EXE})")
    parser.add_argument("--output", type=Path, default=OUTPUT,
                        help="Destination C++ file (default: src/re/dk_data.cpp)")
    parser.add_argument("--check", action="store_true", help="Check the output file against the pinned PE")
    args = parser.parse_args()
    try:
        expected = extract(args.input)
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")
    if args.check:
        if not args.output.is_file() or expected != args.output.read_text(encoding="utf-8"):
            parser.exit(1, f"{args.output} is missing or differs from the pinned PE extraction.\n")
    else:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(expected, encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()
