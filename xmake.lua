set_project("crossdesk")
set_xmakever("3.1.1")
set_license("GPL-3.0-only")

local source_dir = os.getenv("CROSSDESK_SOURCE_DIR") or os.scriptdir()
local desktop_platform = is_plat("windows", "macosx", "linux") or
    (not is_plat("iphoneos", "android", "harmony") and is_host("windows", "macosx", "linux"))

add_rules("mode.release", "mode.debug")
set_languages("c++17")
set_encodings("utf-8")
if is_plat("windows") then
    -- Shared wire targets and third-party packages must use the same CRT as
    -- the native applications; a setting inside apps/cli does not reach them.
    set_runtimes("MT")
end
add_requires("nlohmann_json 3.11.3")

option("CROSSDESK_BUILD_DESKTOP")
    set_default(desktop_platform)
    set_showmenu(true)
    set_description("Build the desktop client")
option_end()

option("CROSSDESK_BUILD_CLI")
    set_default(false)
    set_showmenu(true)
    set_description("Build the terminal controller")
option_end()

local build_desktop = desktop_platform and not is_config("CROSSDESK_BUILD_DESKTOP", false)
local build_cli = has_config("CROSSDESK_BUILD_CLI")
if build_cli and not desktop_platform then
    raise("CrossDesk CLI supports Windows, macOS and Linux")
end

if desktop_platform then
    includes(path.join(source_dir, "apps/desktop/xmake/options.lua"))
    setup_options_and_dependencies(build_desktop)
end

if build_desktop then
    includes(path.join(source_dir, "apps/desktop/xmake/platform.lua"))
    includes(path.join(source_dir, "apps/desktop/xmake/rules/slint.lua"))
    includes(path.join(source_dir, "apps/desktop/xmake/rules/about_resources.lua"))
    includes(path.join(source_dir, "apps/desktop/xmake/rules/build_identity.lua"))
    includes(path.join(source_dir, "apps/desktop/xmake/targets.lua"))

    setup_platform_settings()
end

local wire_dir = path.join(source_dir, "libs/wire")

target("crossdesk_wire")
    set_kind("static")
    add_packages("nlohmann_json", {public = true})
    if is_plat("windows") then
        add_syslinks("ws2_32", "iphlpapi", {public = true})
    end
    add_files(path.join(wire_dir, "src/*.cpp"))
    add_headerfiles(path.join(wire_dir,
        "include/(*.h)"))
    add_includedirs(path.join(wire_dir, "include"), {public = true})
target_end()

-- iOS packages this controller helper alongside the wire and MiniRTC archives.
-- Keep crypto headers out of the Objective-C++ bridge's public include paths.
if is_plat("iphoneos") then
    includes(path.join(source_dir, "deps/submodules/minirtc/thirdparty/openssl"))
    add_requires("openssl3 3.3.2", {system = false, configs = {shared = false}})
    -- MiniRTC patches the TLS socket layout. Both static archives must use its recipe.
    includes(path.join(source_dir, "deps/submodules/minirtc/thirdparty/websocketpp"))
    includes(path.join(source_dir, "libs/controller/mobile_direct.lua"))
    add_requires("asio 1.32.0", "websocketpp 0.8.2", {system = false})
    target("crossdesk_mobile_trust")
        add_mobile_direct_connection(source_dir)
        set_kind("static")
        add_packages("nlohmann_json", "openssl3")
        add_includedirs(path.join(source_dir, "libs/controller/include"), path.join(wire_dir, "include"))
        add_files(path.join(source_dir, "libs/controller/src/mobile_device_trust.cpp"))
        add_files(path.join(source_dir, "libs/controller/src/mobile_game_layout.cpp"))
        add_files(path.join(source_dir, "apps/desktop/src/gui/runtime/cursor_image_decode.cpp"), {defines = "CROSSDESK_MOBILE_CURSOR_DECODER"})
    target_end()

    -- The same clipboard engine as on the desktop, for the app and its extensions.
    target("crossdesk_clipsync")
        set_kind("static")
        add_deps("crossdesk_wire")
        add_packages("nlohmann_json", "openssl3", "asio")
        add_defines("ASIO_STANDALONE")
        add_includedirs(path.join(source_dir, "libs/clipsync/include"), path.join(source_dir, "libs/controller/include"),
            path.join(source_dir, "apps/desktop/src/gui"))
        add_files(path.join(source_dir, "libs/clipsync/src/*.cpp"))
        -- Its Objective-C++ side needs the same headers, which Xcode does not have.
        add_files(path.join(source_dir, "apps/ios/ClipSync/*.mm"),
            path.join(source_dir, "apps/desktop/src/platform/macos/clip_preview.mm"), {mxxflags = "-fobjc-arc"})
    target_end()
end

target("crossdesk_file_browser")
    set_kind("static")
    set_languages("c++20")
    add_deps("crossdesk_wire")
    add_includedirs(path.join(source_dir, "libs/controller/include"), {public = true})
    add_files(path.join(source_dir, "libs/controller/src/file_browser.cpp"))
target_end()

-- Clipboards that stay the same on all of a user's devices, without a remote
-- control session. Shared by the desktop and the mobile clients.
local clipsync_dir = path.join(source_dir, "libs/clipsync")

local function add_clipsync_settings()
    set_languages("c++17")
    add_packages("nlohmann_json", "openssl3", "asio")
    add_defines("ASIO_STANDALONE")
    add_includedirs(path.join(clipsync_dir, "include"), {public = true})
    add_includedirs(path.join(source_dir, "libs/controller/include"))
end

if build_desktop then
    target("crossdesk_clipsync")
        set_kind("static")
        add_clipsync_settings()
        add_deps("crossdesk_wire")
        if is_plat("windows") then
            add_syslinks("Iphlpapi", "Ws2_32", "Crypt32", {public = true})
        end
        add_files(path.join(clipsync_dir, "src/*.cpp"))
    target_end()

    if os.isdir(path.join(clipsync_dir, "tests")) then
        for _, name in ipairs({"clip_hub_test", "clip_p2p_test", "clip_roster_test", "clip_service_test"}) do
            target(name)
                set_kind("binary")
                set_default(false)
                add_clipsync_settings()
                add_deps("crossdesk_clipsync")
                add_files(path.join(clipsync_dir, "tests", name .. ".cpp"))
                if is_plat("linux") then add_syslinks("pthread") end
            target_end()
        end
    end
end

-- CLI source packages omit tests; full checkouts retain these existing targets.
if os.isdir(path.join(wire_dir, "tests")) then
    target("crossdesk_wire_test")
        set_kind("binary")
        set_default(false)
        add_deps("crossdesk_wire")
        add_files(path.join(wire_dir, "tests/wire_test.cpp"))
    target_end()

    target("keyboard_state_wire_test")
        set_kind("binary")
        set_default(false)
        add_deps("crossdesk_wire")
        add_files(path.join(wire_dir,
            "tests/keyboard_state_wire_test.cpp"))
    target_end()

    target("wake_on_lan_test")
        set_kind("binary")
        set_default(false)
        add_deps("crossdesk_wire")
        add_files(path.join(wire_dir, "tests/wake_on_lan_test.cpp"))
    target_end()
end

if build_desktop then
    includes(path.join(source_dir, "deps/submodules"),
        path.join(source_dir, "deps/thirdparty"))
    setup_targets()
end

if build_cli then
    -- Desktop setup already includes MiniRTC and the shared OpenSSL recipe.
    if not build_desktop then
        add_requireconfs("**.openssl", "**.openssl3",
            {version = "3.3.2", system = false, override = true})
        includes(path.join(source_dir, "deps/thirdparty/openssl"))
        includes(path.join(source_dir, "deps/submodules/minirtc"))
    end
    includes(path.join(source_dir, "apps/cli/xmake.lua"))
end
