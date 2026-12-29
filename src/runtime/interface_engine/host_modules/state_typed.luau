--!strict
-- Reads typed UI state values with defaults and bounds.
local function is_finite(v: number): boolean
    return v == v and math.abs(v) < math.huge
end

local function clamp_bounds(v: number, min_v: number?, max_v: number?): number
    local lo: number? = if min_v ~= nil and is_finite(min_v) then min_v else nil
    local hi: number? = if max_v ~= nil and is_finite(max_v) then max_v else nil
    if lo ~= nil and hi ~= nil and lo > hi then
        lo, hi = hi, lo
    end
    local out = v
    if lo ~= nil and out < lo then
        out = lo
    end
    if hi ~= nil and out > hi then
        out = hi
    end
    return out
end

local function truncate_utf8_bytes(s: string, max_bytes: number): string
    local lim = math.max(0, math.floor(max_bytes))
    if #s <= lim then
        return s
    end
    if lim == 0 then
        return ""
    end
    local cut = lim
    while cut > 0 do
        local next_b = string.byte(s, cut + 1)
        if next_b == nil or bit32.band(next_b, 192) ~= 128 then
            break
        end
        cut -= 1
    end
    return string.sub(s, 1, cut)
end

local function read_number(id: string, fallback: number, min_v: number?, max_v: number?): number
    local fb = if is_finite(fallback) then fallback else 0.0
    local raw: any = state.get(id)
    local v = if type(raw) == "number" and is_finite(raw) then raw else fb
    return clamp_bounds(v, min_v, max_v)
end

local function read_int(id: string, fallback: number, min_v: number?, max_v: number?): number
    local fb = if is_finite(fallback) then math.round(fallback) else 0
    local raw: any = state.get(id)
    local v = if type(raw) == "number" and is_finite(raw) then math.round(raw) else fb
    local lo: number? = if min_v ~= nil and is_finite(min_v) then math.round(min_v) else nil
    local hi: number? = if max_v ~= nil and is_finite(max_v) then math.round(max_v) else nil
    return math.round(clamp_bounds(v, lo, hi))
end

local function read_bool(id: string, fallback: boolean): boolean
    local raw: any = state.get(id)
    if type(raw) == "boolean" then
        return raw
    end
    return fallback
end

local function read_str(id: string, fallback: string, max_len: number?): string
    local raw: any = state.get(id)
    local s = if type(raw) == "string" then raw else fallback
    if max_len ~= nil and is_finite(max_len) then
        return truncate_utf8_bytes(s, max_len)
    end
    return s
end

local function sanitize_numbers(src: any, limit: number?): ({ number }, boolean)
    local out: { number } = {}
    if type(src) ~= "table" then
        return out, false
    end
    local n = #src
    if n == 0 then
        return out, next(src) == nil
    end
    local cap = if limit ~= nil then math.min(n, limit) else n
    local found_valid = false
    for i = 1, cap do
        local v = src[i]
        if type(v) == "number" and is_finite(v) then
            table.insert(out, v)
            found_valid = true
        end
    end
    return out, found_valid
end

local function read_numbers(id: string, fallback: { read [number]: number }, max_len: number?): { number }
    local lim: number? = if max_len ~= nil and is_finite(max_len) then math.max(0, math.floor(max_len)) else nil
    local raw: any = state.get(id)
    if type(raw) == "table" then
        local out, valid = sanitize_numbers(raw, lim)
        if valid then
            return out
        end
    end
    local fb_out, _ = sanitize_numbers(fallback, lim)
    return fb_out
end

local M: StateTypedModule = table.freeze({
    number = read_number,
    int = read_int,
    bool = read_bool,
    str = read_str,
    numbers = read_numbers,
})

return M
