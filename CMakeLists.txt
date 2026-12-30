cmake_minimum_required(VERSION 3.20.0)

# FORCE traditional approach to ensure BLE API linking works
# The modern zmk_library approach may not link BLE symbols correctly
zephyr_include_directories(include)
zephyr_include_directories(${APPLICATION_SOURCE_DIR}/include)

# Add status advertisement support - EXACTLY like rgbled-widget
if(CONFIG_ZMK_STATUS_ADVERTISEMENT)
        target_sources(app PRIVATE src/status_advertisement.c)
endif()

# Tandem patch 3: Caps Word state in status flag bit 0.
# ZMK caps word has no event or public state, so build tandem_caps_word.c (ZMK's own
# caps word plus zmk_caps_word_state_changed) in place of ZMK's behavior_caps_word.c.
# The adapter shield has its own copy below, so leave that path alone.
if(CONFIG_ZMK_STATUS_ADVERTISEMENT AND CONFIG_DT_HAS_ZMK_BEHAVIOR_CAPS_WORD_ENABLED AND NOT CONFIG_SHIELD_PROSPECTOR_ADAPTER)
        target_sources(app PRIVATE src/events/caps_word_state_changed.c)
        set_source_files_properties(
                ${APPLICATION_SOURCE_DIR}/src/behaviors/behavior_caps_word.c
                TARGET_DIRECTORY app
                PROPERTIES HEADER_FILE_ONLY ON)
        target_sources(app PRIVATE src/behaviors/tandem_caps_word.c)
endif()

# Tandem patch 5: &tandem_reset, keys that restart the status broadcast (action 0) or
# reset the central, the dongle (action 1). Built whenever the keymap uses it.
if(CONFIG_DT_HAS_ZMK_BEHAVIOR_TANDEM_RESET_ENABLED)
        target_sources(app PRIVATE src/behaviors/tandem_reset.c)
endif()

# Tandem: a split half whose saved pairing no longer matches is paired again by itself.
if(CONFIG_TANDEM_SPLIT_REPAIR)
	target_sources(app PRIVATE src/split_repair.c)
endif()

# Tandem: a dongle left plugged in lets the halves go while the left half runs alone.
if(CONFIG_TANDEM_YIELD_TO_SOLO)
	target_sources(app PRIVATE src/solo_yield.c)
	zephyr_ld_options(-Wl,--wrap=bt_conn_le_create)
endif()

# Tandem: spare layers without "unsaved changes" from the start.
if(CONFIG_ZMK_STATUS_ADVERTISEMENT AND CONFIG_ZMK_KEYMAP_LAYER_REORDERING AND CONFIG_ZMK_KEYMAP_SETTINGS_STORAGE)
	target_sources(app PRIVATE src/tandem_layers.c)
endif()

# Tandem: lights that stay together and each half's cable, over ZMK's own split link.
if(CONFIG_TANDEM_LINK)
	target_sources(app PRIVATE src/tandem_link.c)
	if(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
		zephyr_ld_options(-Wl,--wrap=zmk_split_transport_central_peripheral_event_handler)
		if(CONFIG_ZMK_RGB_UNDERGLOW)
			zephyr_ld_options(-Wl,--wrap=zmk_rgb_underglow_on -Wl,--wrap=zmk_rgb_underglow_off)
		endif()
	else()
		zephyr_ld_options(-Wl,--wrap=zmk_split_transport_peripheral_command_handler)
	endif()
endif()

# Tandem: combos and the knob can be changed from the app, like keys in ZMK Studio.
if(CONFIG_TANDEM_EDIT_MORE)
	target_sources(app PRIVATE src/edit_more.c)
	target_include_directories(app PRIVATE ${APPLICATION_SOURCE_DIR}/src)
	foreach(part combo keymap)
		string(TOUPPER ${part} PART)
		set_property(SOURCE ${APPLICATION_SOURCE_DIR}/src/${part}.c TARGET_DIRECTORY app APPEND PROPERTY
			COMPILE_OPTIONS "-DTANDEM_IN_${PART}" -include "${CMAKE_CURRENT_SOURCE_DIR}/src/edit_more.h")
	endforeach()
	foreach(f set_layer_binding_at_idx check_unsaved_changes save_changes discard_changes reset_settings)
		zephyr_ld_options(-Wl,--wrap=zmk_keymap_${f})
	endforeach()
	zephyr_ld_options(-Wl,--wrap=zmk_behavior_validate_binding)
	target_sources_ifdef(CONFIG_TANDEM_EDIT_MORE_TEST app PRIVATE tests/edit_more/test.c)
endif()

# Tandem: the phone edits while the keyboard types elsewhere. Each file here takes ZMK's own in, with one
# question answered differently.
if(CONFIG_TANDEM_STUDIO_GUEST)
	target_include_directories(app PRIVATE ${APPLICATION_SOURCE_DIR}/src ${APPLICATION_SOURCE_DIR}/src/studio)
	target_sources(app PRIVATE src/studio_guest.c src/studio_guest_rpc.c src/studio_guest_gatt.c)
	set_source_files_properties(
		${APPLICATION_SOURCE_DIR}/src/studio/rpc.c ${APPLICATION_SOURCE_DIR}/src/studio/gatt_rpc_transport.c
		TARGET_DIRECTORY app PROPERTIES HEADER_FILE_ONLY ON)
	target_sources_ifdef(CONFIG_TANDEM_STUDIO_GUEST_TEST app PRIVATE tests/studio_guest/sim.c)
endif()

# Tandem: the last Bluetooth profile is kept for the phone, paired from inside the app.
if(CONFIG_TANDEM_PHONE_SLOT)
	target_sources(app PRIVATE src/phone_slot.c)
endif()

# Tandem: one profile for a computer with two systems. ZMK's ble.c and Zephyr's keys.c get a few lines in front.
if(CONFIG_TANDEM_TWO_SYSTEMS)
	target_sources(app PRIVATE src/two_systems.c)
	target_include_directories(app PRIVATE ${ZEPHYR_BASE}/subsys/bluetooth)
	set_property(SOURCE ${APPLICATION_SOURCE_DIR}/src/ble.c TARGET_DIRECTORY app APPEND PROPERTY
		COMPILE_OPTIONS -include "${CMAKE_CURRENT_SOURCE_DIR}/src/two_systems.h")
	zephyr_ld_options(-Wl,--wrap=bt_id_find_conflict -Wl,--wrap=bt_id_add)
	# Zephyr's own folders come later, so at the very end.
	cmake_language(EVAL CODE "cmake_language(DEFER DIRECTORY [[${APPLICATION_SOURCE_DIR}]] CALL set_property
		SOURCE [[${ZEPHYR_BASE}/subsys/bluetooth/host/keys.c]] TARGET_DIRECTORY subsys__bluetooth__host
		APPEND PROPERTY COMPILE_OPTIONS -include [[${CMAKE_CURRENT_SOURCE_DIR}/src/two_systems_keys.h]])")
endif()

target_sources_ifdef(CONFIG_TANDEM_TWO_SYSTEMS_TEST app PRIVATE tests/two_systems/sim.c)

# Tandem remote input (test branch): phone to dongle keys and mouse.
if(CONFIG_TANDEM_REMOTE_INPUT)
        target_sources(app PRIVATE src/tandem_remote.c)
endif()

# Add scanner mode support.
# status_scanner.c = BLE receive layer, scanner_core.c = keyboard state.
# Both are shield-agnostic and shared by every scanner shield.
if(CONFIG_PROSPECTOR_MODE_SCANNER)
        target_sources(app PRIVATE src/status_scanner.c)
        target_sources(app PRIVATE src/scanner_core.c)

        # Get git describe for scanner version display
        execute_process(
                COMMAND git describe --tags --always
                WORKING_DIRECTORY ${ZEPHYR_CURRENT_MODULE_DIR}
                OUTPUT_VARIABLE PROSPECTOR_GIT_DESCRIBE
                OUTPUT_STRIP_TRAILING_WHITESPACE
                ERROR_QUIET
                RESULT_VARIABLE GIT_RESULT
        )
        if(GIT_RESULT EQUAL 0 AND PROSPECTOR_GIT_DESCRIBE)
                zephyr_compile_definitions(PROSPECTOR_GIT_VERSION="${PROSPECTOR_GIT_DESCRIBE}")
                message(STATUS "Prospector module version: ${PROSPECTOR_GIT_DESCRIBE}")
        endif()
endif()

# DISABLED FOR DEBUG: Custom display/LVGL drivers may be causing boot issues
# Display_test works without these - use Zephyr's built-in drivers instead
# if(CONFIG_SHIELD_PROSPECTOR_ADAPTER OR CONFIG_SHIELD_PROSPECTOR_SCANNER)
#         add_subdirectory(${ZEPHYR_CURRENT_MODULE_DIR}/drivers/display)
#         add_subdirectory(${ZEPHYR_CURRENT_MODULE_DIR}/modules/lvgl)
# endif()

if(CONFIG_SHIELD_PROSPECTOR_ADAPTER)
        if(CONFIG_DT_HAS_ZMK_BEHAVIOR_CAPS_WORD_ENABLED)
                target_sources(app PRIVATE src/events/caps_word_state_changed.c)
                set_source_files_properties(
                        ${APPLICATION_SOURCE_DIR}/src/behaviors/behavior_caps_word.c
                        TARGET_DIRECTORY app
                        PROPERTIES HEADER_FILE_ONLY ON)
                target_sources(app PRIVATE src/behaviors/behavior_caps_word.c)
        endif()

        target_sources(app PRIVATE src/events/split_central_status_changed.c)
        target_sources(app PRIVATE src/split/bluetooth/central_status_changed_observer.c)
endif()

# Scanner shield sources are handled by boards/shields/prospector_scanner/CMakeLists.txt

# Tandem: say plainly what is wrong instead of failing on a missing function later.
if(CONFIG_TANDEM)
	if("${KERNEL_VERSION_MAJOR}.${KERNEL_VERSION_MINOR}" VERSION_LESS 4.1)
		message(FATAL_ERROR "Tandem needs ZMK main (Zephyr 4.1 or newer). Set zmk to revision: main, or a commit of it, in config/west.yml.")
	endif()
	if(NOT CONFIG_ZMK_BLE)
		message(WARNING "CONFIG_TANDEM does nothing on a board without Bluetooth.")
	endif()
	if(CONFIG_ZMK_STATUS_ADVERTISEMENT AND NOT CONFIG_ZMK_STUDIO)
		message(STATUS "Tandem: no editing from the phone, ZMK Studio is off or this keyboard has no physical layout.")
	endif()
endif()
