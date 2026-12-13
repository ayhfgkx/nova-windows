-- 导航桥是宿主扩展；原版 1.0.6 缺少它时保持无副作用。
local function available()
    return type(nova.navigation) == "function"
        and type(nova.move_cursor) == "function"
        and type(nova.capture_keys) == "function"
end

local function trace(event, fields)
    if type(nova.trace) == "function" then nova.trace(event, fields) end
end

local function config()
    local settings = nova.settings or {}
    local modifier = settings.modifier or "ctrl"
    local mode = settings.mode or "before"
    local scope = settings.scope or "matched"
    local modifiers = { ctrl = 4, alt = 8 }
    if not modifiers[modifier] or (mode ~= "any" and mode ~= "before" and mode ~= "after")
        or (scope ~= "matched" and scope ~= "all") then return nil end
    return { modifier = modifiers[modifier], mode = mode, scope = scope,
        hook = settings.hook == true,
        elevated = settings.hook == true and settings.elevated == true }
end

local function navigation(ctx)
    if ctx:get_option("ascii_mode") or not ctx:is_composing() then return nil end
    local info = nova.navigation(ctx)
    if not info or type(info.raw) ~= "string" or info.raw == "" then return nil end
    return info
end

local function targets(info, mode)
    local result = {}
    local function add(index, position)
        local letter = info.raw:sub(index + 1, index + 1):lower()
        if letter:match("^[a-z]$") then
            result[#result + 1] = { letter = letter, position = position }
        end
    end
    if mode == "any" then
        for index = 0, #info.raw - 1 do add(index, index + 1) end
    else
        for _, segment in ipairs(info.segments or {}) do
            if type(segment.from) == "number" and type(segment.to) == "number"
                and segment.from >= 0 and segment.from < segment.to and segment.to <= #info.raw then
                add(segment.from, mode == "before" and segment.from or segment.to)
            end
        end
    end
    return result
end

return {
    on_filter = function(_cands, ctx)
        if not available() then return nil end
        local options = config()
        local info = options and navigation(ctx)
        if not info then
            nova.capture_keys(ctx, nil)
            return nil
        end
        local mask, seen = 0, {}
        for _, target in ipairs(targets(info, options.mode)) do
            if not seen[target.letter] then
                mask = mask + 2 ^ (target.letter:byte() - 97)
                seen[target.letter] = true
            end
        end
        trace("capture_requested", { modifier = options.modifier, mode = options.mode,
            mask = mask, scope = options.scope == "all" and 1 or 0,
            hook = options.hook, elevated = options.elevated })
        nova.capture_keys(ctx, {
            modifier = options.modifier, scope = options.scope == "all" and 1 or 0,
            mask = mask, hook = options.hook, elevated = options.elevated,
        })
        return nil
    end,

    on_key = function(key, ctx)
        if not available() then return nil end
        local options = config()
        if not options then return nil end
        local code = key.keycode
        if type(code) ~= "number" or code < 97 or code > 122 then return nil end
        if key:release() then
            if type(key.modifier) == "number" and key.modifier % 1073741824 == options.modifier then
                trace("key_release", { keycode = code, modifier = key.modifier })
            end
            return nil
        end
        if key.modifier ~= options.modifier or key:shift()
            or (type(key.super) == "function" and key:super()) then return nil end
        local info = navigation(ctx)
        if not info then return nil end
        local letter, first, next_target = string.char(code), nil, nil
        for _, target in ipairs(targets(info, options.mode)) do
            if target.letter == letter then
                if not first or target.position < first then first = target.position end
                if info.focused and target.position > info.cursor
                    and (not next_target or target.position < next_target) then
                    next_target = target.position
                end
            end
        end
        local position = next_target or first
        if position then
            trace("target_selected", { keycode = code, modifier = options.modifier,
                mode = options.mode, cursor = info.cursor, target = position,
                segment_count = #(info.segments or {}) })
            local moved = nova.move_cursor(ctx, position, options.mode == "before")
            trace("navigation_requested", { target = position, mode = options.mode, moved = moved })
            if moved then return true end
            return 0
        end
        trace("target_miss", { keycode = code, mode = options.mode,
            scope = options.scope == "all" and 1 or 0 })
        if options.scope == "all" then return true end
        return 0
    end,
}
