--!strict
-- Hoodwink Native GTA VI Smartphone App & Controller Bridge (`scripts/hoodwink_phone.luau`)
--
-- Pairs with `plugins/hoodwink.asi` over VISE's ABI 1.3 event bus:
--   1. Registers "Hoodwink" directly on Lucia & Jason's GTA VI smartphone home grid
--      with the dark-mode Hoodwink app icon (via `phone_app` + `game_ui`) and syncs
--      unread notification dots (`g.phone.app_dot`).
--   2. When opened from the in-game phone, docks Hoodwink smoothly over the phone
--      (~0.08s rect updates during slide-in), releases the native phone overlay claim
--      cleanly using `app_id` on close or Phone -> ExpandedF7 transition, and enforces
--      a 3.0s C++ heartbeat fail-safe so controls can never stay permanently locked.
--   3. While Hoodwink is open, reads binary-verified 1.0.2.1 `PAD::` menu & trigger
--      inputs (DualSense, DualShock, Xbox, and any controller GTA VI sees), emits
--      periodic `hoodwink:luau_heartbeat` pings so C++ avoids dual gamepad polling,
--      and disables conflicting gameplay, camera look, pause, and cancel actions so
--      the camera never spins, Esc never opens Pause, and B/Circle never kills the
--      underlying native phone while navigating sub-screens.

local PhoneApp = require("phone_app")
local GameUI = require("game_ui")

local EVT_UI_CONTROL     = "hoodwink:ui_control"
local EVT_UI_INPUT       = "hoodwink:ui_input"
local EVT_UI_STATE       = "hoodwink:ui_state"
local EVT_LUAU_HEARTBEAT = "hoodwink:luau_heartbeat"
local EVT_CPP_HEARTBEAT  = "hoodwink:cpp_heartbeat"
local EVT_UNREAD         = "hoodwink:unread"

local OVERLAY_TOKEN = 91029
local CPP_WATCHDOG_SEC = 3.0
local LUAU_HEARTBEAT_INTERVAL = 0.50
local PHONE_RECT_POLL_INTERVAL = 0.08

-- Binary-verified GTA VI 1.0.2.1 control hashes (JOAAT32 of INPUT_* actions).
local PAD_READ: { [string]: { number } } = {
    up        = { 0x911CB09E, 0x0DC15ADD, 0x6319DB71 },
    down      = { 0x4403F97F, 0xB1DA5574, 0x05CA7C52 },
    left      = { 0xAD7FCC5B, 0x1AF81D9E, 0xA65EBAB4 },
    right     = { 0x65F9EC5B, 0x82A9B758, 0xDEB34313 },
    accept    = { 0x43DBF61F, 0x201206BD, 0x37933367, 0xC7B5340A },
    back      = { 0x308588E6, 0x22A3B800, 0x156F7119 },
    alt       = { 0xFBD7B3E6, 0xA4DB0458, 0x6DB8C62F },
    extra     = { 0xD596CFB0, 0x771D6E13, 0x7C0162C0 },
    tab_left  = { 0xCBD5B26E, 0xE624C062, 0xE885EF16 },
    tab_right = { 0x110AD1D2, 0x91E9231C, 0x17BEC168 },
    page_up   = { 0x51104035, 0x2B314A1E, 0x26E9DC00, 0xC36E772E }, -- LT / secondary tab left / scroll up
    page_down = { 0x6FED71BC, 0x26E9CD17, 0x8CC9CD42, 0x8ABAF8BE }, -- RT / secondary tab right / scroll down
}

local PAD_BLOCK: { number } = {
    -- Camera look axes (prevents mouse/stick from spinning GTA camera behind Hoodwink)
    0xA987235F, -- INPUT_LOOK_LR
    0xD2047988, -- INPUT_LOOK_UD
    0xC0651D40, -- INPUT_LOOK_UP_ONLY
    0x8ED92E16, -- INPUT_LOOK_DOWN_ONLY
    0x08F8BC6D, -- INPUT_LOOK_LEFT_ONLY
    0xA1EB1353, -- INPUT_LOOK_RIGHT_ONLY
    0x3C38CE23, -- INPUT_VEH_LOOK_LR
    0x18597A71, -- INPUT_VEH_LOOK_UD
    -- Pause menu & frontend/phone navigation, accept, cancel, and extra options
    -- Block EVERY frontend & cellphone action while Hoodwink is open so D-Pad/A/X/B
    -- can NEVER leak to the underlying GTA VI phone home grid (e.g. opening the Map or Reminders).
    0xD82E0BD2, -- INPUT_FRONTEND_PAUSE
    0x4A903C11, -- INPUT_FRONTEND_PAUSE_ALTERNATE
    0x43DBF61F, -- INPUT_FRONTEND_ACCEPT (A / Cross)
    0x201206BD, -- INPUT_FRONTEND_ACCEPT alt
    0xC7B5340A, -- INPUT_FRONTEND_RDOWN / accept alt
    0x37933367, -- INPUT_CELLPHONE_SELECT
    0x308588E6, -- INPUT_FRONTEND_CANCEL (B / Circle)
    0x156F7119, -- INPUT_FRONTEND_CANCEL alt
    0x22A3B800, -- INPUT_CELLPHONE_CANCEL_ALT
    0xDD833287, -- INPUT_CELLPHONE_CANCEL
    0x911CB09E, -- INPUT_FRONTEND_UP
    0x0DC15ADD, -- INPUT_CELLPHONE_UP
    0x6319DB71, -- menu up
    0x4403F97F, -- INPUT_FRONTEND_DOWN
    0xB1DA5574, -- INPUT_CELLPHONE_DOWN
    0x05CA7C52, -- menu down
    0xAD7FCC5B, -- INPUT_FRONTEND_LEFT
    0x1AF81D9E, -- INPUT_CELLPHONE_LEFT
    0xA65EBAB4, -- menu left
    0x65F9EC5B, -- INPUT_FRONTEND_RIGHT
    0x82A9B758, -- INPUT_CELLPHONE_RIGHT
    0xDEB34313, -- menu right
    0xFBD7B3E6, -- INPUT_FRONTEND_X / alt
    0xA4DB0458, -- INPUT_CELLPHONE_EXTRA_OPTION (prevents native REMINDERS (X) opening under Hoodwink)
    0x6DB8C62F, -- alt secondary
    0xD596CFB0, -- INPUT_FRONTEND_Y / extra
    0x771D6E13, -- extra alt
    0x7C0162C0, -- extra secondary
    0xCBD5B26E, -- INPUT_FRONTEND_LB
    0xE624C062, -- tab_left alt
    0xE885EF16, -- tab_left secondary
    0x110AD1D2, -- INPUT_FRONTEND_RB
    0x91E9231C, -- tab_right alt
    0x17BEC168, -- tab_right secondary
    0x51104035, -- INPUT_FRONTEND_LT
    0x2B314A1E, -- page_up alt
    0x26E9DC00, -- page_up secondary
    0xC36E772E, -- page_up tertiary
    0x6FED71BC, -- INPUT_FRONTEND_RT
    0x26E9CD17, -- page_down alt
    0x8CC9CD42, -- page_down secondary
    0x8ABAF8BE, -- page_down tertiary
    -- Core gameplay & vehicle controls
    0x4CF871D0, -- phone
    0x0F39B3D4, -- radar mode
    0x972F8D1E, -- character wheel
    0xE8342FF2, -- multiplayer info
    0x580C4473, -- HUD special
    0xF1301666, -- vehicle headlight
    0xAC4BD4F1, -- wheel menu
    0xD9D0E1C0, -- jump
    0x8FFC75D6, -- sprint
    0xCEFD9220, -- enter vehicle
    0x07CE1E61, -- attack
    0xF84FA74F, -- aim
    0xB2F377E8, -- melee
    0xE30CD707, -- reload
    0xDE794E3E, -- cover
    0xDB096B85, -- duck
    0x06052D11, -- dive
    0x7DCA9C75, -- talk
    0xB73BCA77, -- context
    0xF19BE385, -- context secondary
    0x9469BE68, -- draw weapon
    0xCEE12B50, -- special ability
    0xD0842EDF, -- next weapon
    0xF78D7337, -- previous weapon
    0x7F8D09B8, -- next camera
    0x9959A6F0, -- look behind
    0xF8982F00, -- lock-on
    0xF63A17F9, 0x26A18F47, 0x09A92B8B, -- lock-on options
    0xF6BB7378, 0x424BD2D2, -- interact
    0xFEFAB9B4, -- vehicle exit
    0x63A0D258, -- horn
    0x65D24C98, -- handbrake
    0x22E0F7E7, 0x9785CE13, -- radio
    0x889A626F, -- vehicle weapon
    0x4D8FB4C1, 0xFDA83190, -- move
}

local PAD_BLOCK_SET: { [number]: boolean } = {}
for _, h in ipairs(PAD_BLOCK) do
    PAD_BLOCK_SET[h] = true
end

local REPEAT_ACTIONS: { [string]: boolean } = {
    up = true, down = true, left = true, right = true,
    page_up = true, page_down = true,
}

local ACTIONS_ORDER = {
    "up", "down", "left", "right", "accept", "back", "alt", "extra",
    "tab_left", "tab_right", "page_up", "page_down",
}

local app_registered = false
local app_id: number? = nil
local mount_retry_timer = 0.0
local hoodwink_open = false
local opened_from_phone = false
local overlay_claimed = false
local active_overlay_token: number? = nil
local settle_timer = 0.0
local release_block_timer = 0.0
local combo_was_down = false
local combo_wait_release = false
local held_sec: { [string]: number } = {}
local next_rep: { [string]: number } = {}
local last_rect_push = 0.0
local luau_hb_accum = 0.0
local cpp_silent_sec = 0.0
local last_unread_dot = false
local disabled_ctrl_probed = false
local has_disabled_ctrl_native = false

local function natives_ok(): boolean
    return vise ~= nil and vise.native ~= nil and type(vise.native.available) == "function"
        and vise.native.available() == true
end

local function emit(name: string, payload: { [string]: any })
    if vise ~= nil and vise.events ~= nil and type(vise.events.emit) == "function" then
        pcall(vise.events.emit, name, payload)
    end
end

local function probe_disabled_control_natives()
    if disabled_ctrl_probed or not natives_ok() then
        return
    end
    disabled_ctrl_probed = true
    local ok, _ = pcall(vise.native.call, "PAD::IS_DISABLED_CONTROL_PRESSED", "i32,u32->b", 0, 0x156F7119)
    has_disabled_ctrl_native = ok
end

local function raw_pad_down_fn(): ((string) -> boolean)?
    if vise == nil or type(vise.input) ~= "table" then
        return nil
    end
    local inp: any = vise.input
    if type(inp.pad_is_down) == "function" then
        return inp.pad_is_down
    end
    if type(inp.pad_down) == "function" then
        return inp.pad_down
    end
    return nil
end

local function has_raw_pad_api(): boolean
    return raw_pad_down_fn() ~= nil
end

local function raw_pad_action_down(action: string): boolean
    local pad_fn = raw_pad_down_fn()
    if pad_fn == nil then
        return false
    end
    local pad_btn_map: { [string]: string } = {
        accept = "A",
        back = "B",
        alt = "X",
        extra = "Y",
        tab_left = "LB",
        tab_right = "RB",
        page_up = "LT",
        page_down = "RT",
        up = "DPAD_UP",
        down = "DPAD_DOWN",
        left = "DPAD_LEFT",
        right = "DPAD_RIGHT",
    }
    local btn = pad_btn_map[action]
    if btn ~= nil then
        local ok_b, bd = pcall(pad_fn, btn)
        if ok_b and bd == true then
            return true
        end
    end
    if type(vise.input.pad_axis) == "function" then
        if action == "up" or action == "down" then
            local ok_ly, ly = pcall(vise.input.pad_axis, "LY")
            if ok_ly and type(ly) == "number" then
                if action == "up" and ly > 0.55 then return true end
                if action == "down" and ly < -0.55 then return true end
            end
        elseif action == "left" or action == "right" then
            local ok_lx, lx = pcall(vise.input.pad_axis, "LX")
            if ok_lx and type(lx) == "number" then
                if action == "left" and lx < -0.55 then return true end
                if action == "right" and lx > 0.55 then return true end
            end
        elseif action == "page_up" then
            local ok_lt, lt = pcall(vise.input.pad_axis, "LT")
            if ok_lt and type(lt) == "number" and lt > 0.6 then
                return true
            end
        elseif action == "page_down" then
            local ok_rt, rt = pcall(vise.input.pad_axis, "RT")
            if ok_rt and type(rt) == "number" and rt > 0.6 then
                return true
            end
        end
    end
    return false
end

local function pad_action_down(action: string): boolean
    -- Prefer raw VISE controller state (completely unaffected by PAD::DISABLE_CONTROL_ACTION!)
    if raw_pad_action_down(action) then
        return true
    end

    -- When Hoodwink is open and all frontend/phone PAD controls are blocked, only read PAD::
    -- if raw VISE pad API is unavailable (and even then, C++ SDL3/XInput handles hardware polling).
    if hoodwink_open then
        return false
    end

    if natives_ok() then
        probe_disabled_control_natives()
        local hashes = PAD_READ[action]
        if hashes ~= nil then
            for _, h in ipairs(hashes) do
                if (PAD_BLOCK_SET[h] or h == 0x43DBF61F) and has_disabled_ctrl_native then
                    local ok_d, dp = pcall(vise.native.call, "PAD::IS_DISABLED_CONTROL_PRESSED", "i32,u32->b", 0, h)
                    if ok_d and dp == true then
                        return true
                    end
                    local ok_dj, djp = pcall(vise.native.call, "PAD::IS_DISABLED_CONTROL_JUST_PRESSED", "i32,u32->b", 0, h)
                    if ok_dj and djp == true then
                        return true
                    end
                end
                local ok, pressed = pcall(vise.native.call, "PAD::IS_CONTROL_PRESSED", "i32,u32->b", 0, h)
                if ok and pressed == true then
                    return true
                end
                local ok_j, jpressed = pcall(vise.native.call, "PAD::IS_CONTROL_JUST_PRESSED", "i32,u32->b", 0, h)
                if ok_j and jpressed == true then
                    return true
                end
            end
        end
    end
    return false
end

local function block_gameplay_controls()
    if not natives_ok() then
        return
    end
    -- Disable on both control group 0 (PLAYER_CONTROL) and 2 (FRONTEND_CONTROL) with
    -- disableRelatedActions=true so A / D-Pad / X / B never bleed into GTA VI's native
    -- phone home screen, Map app, Reminders, or Pause menu while Hoodwink is open.
    for _, h in ipairs(PAD_BLOCK) do
        pcall(vise.native.call, "PAD::DISABLE_CONTROL_ACTION", "i32,u32,b->", 0, h, true)
        pcall(vise.native.call, "PAD::DISABLE_CONTROL_ACTION", "i32,u32,b->", 2, h, true)
    end
end

-- Belt-and-suspenders safety net: stops HUD_PauseMenu blur (0xF4089660) if hoodwink.asi
-- ever unloads abruptly while Focused App Takeover is open.
local function stop_focused_blur_failsafe()
    if not natives_ok() then
        return
    end
    local ok, playing = pcall(vise.native.call, "0x651F95D81107C58A", "u32->b", 0xF4089660)
    if ok and playing == true then
        pcall(vise.native.call, "0x0A91EC79125A3413", "u32->", 0xF4089660)
    end
end

local function current_overlay_token(): number
    if type(app_id) == "number" and app_id > 0 then
        return app_id
    end
    return OVERLAY_TOKEN
end

local function sync_phone_overlay(want: boolean)
    if want == overlay_claimed then
        return
    end
    local g = (vise :: any).gameui
    if type(g) == "table" and type(g.phone) == "table" and type(g.phone.overlay_set) == "function" then
        if want then
            local tok = current_overlay_token()
            pcall(g.phone.overlay_set, tok, true, "Hoodwink")
            active_overlay_token = tok
        else
            local tok = active_overlay_token or current_overlay_token()
            pcall(g.phone.overlay_set, tok, false)
            active_overlay_token = nil
        end
    else
        active_overlay_token = nil
    end
    overlay_claimed = want
end

local function apply_phone_unread_dot(has_unread: boolean)
    last_unread_dot = has_unread
    if type(app_id) ~= "number" or app_id <= 0 then
        return
    end
    local g = (vise :: any).gameui
    if type(g) == "table" and type(g.phone) == "table" and type(g.phone.app_dot) == "function" then
        pcall(g.phone.app_dot, app_id, has_unread)
    end
end

-- Exact 32x32 circular fallback rasterization of the Hoodwink phone app icon
-- (#45EBB0 Mint circle matching GTA VI's circular phone tiles + #08090B 16-vertex
-- W-Arrow polygon) in case `picture_load` is unavailable on a custom layout.
local W_ARROW_POLY: { { number } } = {
    { 10.738 + 0.000,  19.948 + 10.087 },
    { 10.738 + 10.526, 19.948 + 10.087 },
    { 10.738 + 12.719, 19.948 + 28.508 },
    { 10.738 + 23.683, 19.948 + 10.087 },
    { 10.738 + 32.455, 19.948 + 10.087 },
    { 10.738 + 34.648, 19.948 + 28.508 },
    { 10.738 + 44.297, 19.948 + 10.965 },
    { 10.738 + 36.841, 19.948 + 9.649  },
    { 10.738 + 60.524, 19.948 + 0.000  },
    { 10.738 + 59.208, 19.948 + 24.561 },
    { 10.738 + 53.507, 19.948 + 17.105 },
    { 10.738 + 39.034, 19.948 + 42.104 },
    { 10.738 + 28.069, 19.948 + 42.104 },
    { 10.738 + 25.876, 19.948 + 24.999 },
    { 10.738 + 15.789, 19.948 + 42.104 },
    { 10.738 + 4.824,  19.948 + 42.104 },
}

local function point_in_poly(px: number, py: number, poly: { { number } }): boolean
    local inside = false
    local j = #poly
    for i = 1, #poly do
        local xi, yi = poly[i][1], poly[i][2]
        local xj, yj = poly[j][1], poly[j][2]
        if ((yi > py) ~= (yj > py)) and (px < (xj - xi) * (py - yi) / (yj - yi) + xi) then
            inside = not inside
        end
        j = i
    end
    return inside
end

local function build_fallback_icon_rgba(): buffer
    local sz = 32
    local buf = buffer.create(sz * sz * 4)
    local cx, cy = 41.0, 41.0
    local r_outer = 41.0 * (63.6 / 64.0)
    local arrow_scale = 0.87
    local opt_dx, opt_dy = -0.8, 0.9
    for y = 0, sz - 1 do
        local sy = ((y + 0.5) / sz) * 82.0
        for x = 0, sz - 1 do
            local sx = ((x + 0.5) / sz) * 82.0
            -- Circular mask (viewBox 82x82) matching GTA VI's circular phone app tiles
            local dx = sx - cx
            local dy = sy - cy
            local dist = math.sqrt(dx * dx + dy * dy)
            local r, g, b, a = 0, 0, 0, 0
            if dist <= r_outer then
                local ax = (sx - cx - opt_dx) / arrow_scale + cx
                local ay = (sy - cy - opt_dy) / arrow_scale + cy
                if point_in_poly(ax, ay, W_ARROW_POLY) then
                    r, g, b, a = 8, 9, 11, 255      -- #08090B Night W-Arrow
                else
                    r, g, b, a = 69, 235, 176, 255  -- #45EBB0 Hoodwink Mint
                end
            end
            local off = (y * sz + x) * 4
            buffer.writeu8(buf, off, r)
            buffer.writeu8(buf, off + 1, g)
            buffer.writeu8(buf, off + 2, b)
            buffer.writeu8(buf, off + 3, a)
        end
    end
    return buf
end

local function on_phone_app_opened(opened_id: number)
    if type(opened_id) == "number" and opened_id > 0 and app_id == nil then
        app_id = opened_id
    end
    local rect = PhoneApp.screen_pixels()
    hoodwink_open = true
    opened_from_phone = true
    settle_timer = 0.25 -- swallow the A/Cross press that launched the phone tile
    cpp_silent_sec = 0.0
    luau_hb_accum = LUAU_HEARTBEAT_INTERVAL -- immediately sync raw_pad ownership on open
    last_rect_push = PHONE_RECT_POLL_INTERVAL -- push fresh rect on next tick as phone finishes sliding
    sync_phone_overlay(true)
    emit(EVT_UI_CONTROL, {
        action = "open_phone",
        from_phone = true,
        app_id = app_id or 0,
        x = rect.x,
        y = rect.y,
        w = rect.w,
        h = rect.h,
    })
end

local function try_register_phone_app()
    if app_registered then
        return
    end
    local g = (vise :: any).gameui
    if type(g) ~= "table" or type(g.available) ~= "function" then
        return
    end
    local ok_av, avail = pcall(g.available)
    if not ok_av or avail ~= true then
        return
    end

    -- 1) Primary: Mint Hoodwink 256x256 PNG app icon staged at scripts/hoodwink/hoodwink_app_icon.png
    local id, err = PhoneApp.register_home({
        id = "hoodwink",
        label = "Hoodwink",
        icon_path = "hoodwink/hoodwink_app_icon.png",
        on_open = on_phone_app_opened,
    })
    if type(id) == "number" and id > 0 then
        app_registered = true
        app_id = id
        if last_unread_dot then
            apply_phone_unread_dot(true)
        end
        pcall(vise.log, "[Hoodwink Phone] Registered GTA VI smartphone app tile (id=" .. tostring(id) .. ", icon=hoodwink_app_icon.png)")
        return
    end

    -- 2) Fallback: exact embedded Mint circular W-Arrow icon buffer (32x32) via picture_rgba
    if type(g.picture_rgba) == "function" then
        local ok_pic, pic_key = pcall(g.picture_rgba, "hoodwink_app_fallback", 32, 32, build_fallback_icon_rgba())
        if ok_pic and type(pic_key) == "string" and pic_key ~= "" then
            local id2, err2 = PhoneApp.register_home({
                id = "hoodwink",
                label = "Hoodwink",
                icon_key = pic_key,
                on_open = on_phone_app_opened,
            })
            if type(id2) == "number" and id2 > 0 then
                app_registered = true
                app_id = id2
                if last_unread_dot then
                    apply_phone_unread_dot(true)
                end
                pcall(vise.log, "[Hoodwink Phone] Registered GTA VI smartphone app tile (id=" .. tostring(id2) .. ", fallback icon; png err=" .. tostring(err) .. ")")
                return
            end
            err = err2
        end
    end

    -- Retry on transient startup before phone_app_events is ready
    if err ~= nil then
        mount_retry_timer = 1.0
    end
end

-- Sync open/closed state, mode transitions, C++ heartbeat, and unread badge from hoodwink.asi
if vise ~= nil and vise.events ~= nil and type(vise.events.on) == "function" then
    vise.events.on(EVT_UI_STATE, function(payload: any)
        cpp_silent_sec = 0.0
        if type(payload) ~= "table" then
            return
        end
        local now_open = payload.open == true
        local mode = payload.mode

        if now_open and mode == "f7" then
            -- Phone -> ExpandedF7 transition: release native phone overlay claim cleanly
            -- while keeping Hoodwink open and gameplay controls blocked.
            if not hoodwink_open then
                settle_timer = 0.16
                table.clear(held_sec)
                table.clear(next_rep)
            end
            opened_from_phone = false
            sync_phone_overlay(false)
            hoodwink_open = true
            return
        end

        if now_open and not hoodwink_open then
            settle_timer = 0.16
            table.clear(held_sec)
            table.clear(next_rep)
        elseif not now_open and hoodwink_open then
            local menu_up = false
            if vise ~= nil and vise.native ~= nil and type(vise.native.is_menu_open) == "function" then
                local ok_m, m = pcall(vise.native.is_menu_open)
                menu_up = ok_m and m == true
            end
            release_block_timer = if menu_up then 0.0 else 0.22
            opened_from_phone = false
            sync_phone_overlay(false)
        elseif not now_open then
            opened_from_phone = false
            sync_phone_overlay(false)
        end
        hoodwink_open = now_open
    end)

    vise.events.on(EVT_CPP_HEARTBEAT, function(payload: any)
        cpp_silent_sec = 0.0
        if type(payload) == "table" and payload.open == false and hoodwink_open then
            release_block_timer = 0.20
            opened_from_phone = false
            hoodwink_open = false
            sync_phone_overlay(false)
        end
    end)

    vise.events.on(EVT_UNREAD, function(payload: any)
        cpp_silent_sec = 0.0
        if type(payload) == "table" then
            apply_phone_unread_dot(payload.unread == true)
        end
    end)
end

vise.on_tick(function(dt: number)
    local step = if type(dt) == "number" and dt == dt and dt > 0 and dt < 1.0 then dt else 0.016

    -- Keep native GTA VI GameUI phone app open-event polling alive every tick
    pcall(GameUI.update)

    if not app_registered then
        mount_retry_timer -= step
        if mount_retry_timer <= 0.0 then
            mount_retry_timer = 0.5
            try_register_phone_app()
        end
    end

    -- Periodic heartbeat to hoodwink.asi so C++ knows whether Luau owns raw gamepad polling
    -- (raw_pad=true -> Luau owns input; raw_pad=false -> C++ SDL3/XInput owns hardware polling
    -- while Luau blocks 100% of GTA VI PAD actions so A/D-Pad never leak to Map/Phone!).
    luau_hb_accum += step
    if luau_hb_accum >= LUAU_HEARTBEAT_INTERVAL then
        luau_hb_accum = 0.0
        emit(EVT_LUAU_HEARTBEAT, {
            alive = true,
            app_id = app_id or 0,
            open = hoodwink_open,
            raw_pad = has_raw_pad_api(),
        })
    end

    -- 3.0s heartbeat fail-safe: if C++ stops responding (e.g. .asi unloaded/reloaded),
    -- auto-clear open state and release phone overlay so controls can NEVER stay locked!
    if hoodwink_open then
        cpp_silent_sec += step
        if cpp_silent_sec >= CPP_WATCHDOG_SEC then
            cpp_silent_sec = 0.0
            hoodwink_open = false
            opened_from_phone = false
            release_block_timer = 0.0
            sync_phone_overlay(false)
            stop_focused_blur_failsafe()
            emit(EVT_UI_CONTROL, { action = "close" })
            table.clear(held_sec)
            table.clear(next_rep)
            pcall(vise.log, "[Hoodwink Phone] Watchdog: C++ heartbeat lost for 3.0s; releasing controls cleanly")
            return
        end
    else
        cpp_silent_sec = 0.0
    end

    if settle_timer > 0.0 then
        settle_timer = math.max(0.0, settle_timer - step)
    end
    if release_block_timer > 0.0 then
        release_block_timer = math.max(0.0, release_block_timer - step)
    end

    -- If launched from the GTA VI smartphone and the player puts the phone away, close cleanly;
    -- otherwise keep phone_overlay_set claimed if GTA VI rebuilt the home grid underneath us.
    if opened_from_phone and hoodwink_open then
        local g = (vise :: any).gameui
        if type(g) == "table" and type(g.phone) == "table" then
            if type(g.phone.is_open) == "function" then
                local ok_o, is_open = pcall(g.phone.is_open)
                if ok_o and is_open == false then
                    opened_from_phone = false
                    hoodwink_open = false
                    sync_phone_overlay(false)
                    emit(EVT_UI_CONTROL, { action = "close_from_phone" })
                end
            end
            if opened_from_phone and hoodwink_open and type(g.phone.screen_state) == "function" then
                local ok_st, st = pcall(g.phone.screen_state)
                if ok_st and type(st) == "table" and st.home_active == true and st.native_overlay_busy == false then
                    overlay_claimed = false
                    sync_phone_overlay(true)
                end
            end
        end
    end

    -- Read global controller toggle combo (LB + RB + D-Pad Up) & nav inputs BEFORE disabling
    -- gameplay controls so disabled controls never swallow navigation edges.
    local lb_down = pad_action_down("tab_left")
    local rb_down = pad_action_down("tab_right")
    local combo = lb_down and rb_down and pad_action_down("up")
    if combo and not combo_was_down then
        emit(EVT_UI_CONTROL, { action = "toggle_phone" })
        settle_timer = 0.25
        combo_wait_release = true
    end
    combo_was_down = combo
    if combo_wait_release and not lb_down and not rb_down then
        combo_wait_release = false
    end

    if hoodwink_open and not combo and settle_timer <= 0.0 then
        -- Forward native GTA VI PAD:: button presses (supports DualSense, DualShock, Xbox, etc.)
        for _, action in ipairs(ACTIONS_ORDER) do
            if combo_wait_release and (action == "tab_left" or action == "tab_right" or action == "up") then
                held_sec[action] = nil
                next_rep[action] = nil
                continue
            end
            local down = pad_action_down(action)
            if down then
                local t = held_sec[action]
                if t == nil then
                    held_sec[action] = 0.0
                    next_rep[action] = 0.34
                    emit(EVT_UI_INPUT, { action = action })
                else
                    t += step
                    held_sec[action] = t
                    if REPEAT_ACTIONS[action] and t >= (next_rep[action] or 0.34) then
                        local interval = if t >= 1.8 then 0.055 elseif t >= 0.9 then 0.072 else 0.09
                        next_rep[action] = t + interval
                        emit(EVT_UI_INPUT, { action = action })
                    end
                end
            else
                held_sec[action] = nil
                next_rep[action] = nil
            end
        end
    else
        table.clear(held_sec)
        table.clear(next_rep)
    end

    -- Block Lucia/Jason gameplay movement, camera look, pause, and cancel while Hoodwink is open
    if hoodwink_open or release_block_timer > 0.0 then
        block_gameplay_controls()
    end
end)

if vise ~= nil and type(vise.on_unload) == "function" then
    vise.on_unload(function(_reason: string)
        apply_phone_unread_dot(false)
        sync_phone_overlay(false)
        stop_focused_blur_failsafe()
        pcall(GameUI.close_all)
        app_registered = false
        app_id = nil
        hoodwink_open = false
        opened_from_phone = false
    end)
end

pcall(vise.log, "[Hoodwink Phone] Companion script loaded (native phone tile + DualSense/Xbox PAD bridge)")
