// AnimeLogon's own program for a component's declared sources (<sources>, alc.h), run by the
// component's backend (backendruntime.h) in the same sandboxed state as the component's own script,
// before it. It is Lua so that it goes through exactly what a script's fetch goes through: the network
// process, the network list, the secrets put in only where they are bound. The runtime gives it two
// functions of its own:
//   requests()   each source: {id, kind, every, items, days, size, keyed, fields = {{id, kind, max,
//                path}...}, feeds = {<Feed module id> = true}, fetches = {{key, url, headers} or
//                {key, error}...}}, the addresses worked out for the placements on the screen now
//   picture      picture(bytes, side), as a script has it
// It writes store.<id> (or store.<id>[key] for a source fetched once per setting) as alc.h says:
// what it read, `updated`, `checked` and `error`.
namespace animelogon::backend {

extern const char *const kSourcesScript;
const char *const kSourcesScript = R"lua(
local requests, picture = ...
local fetch, json_decode, rss_decode, ics_decode = fetch, json.decode, rss.decode, ics.decode
local every, after, on_instances, on_change = every, after, on_instances, on_change
local time, date, sort, offset, mathtype, min = os.time, os.date, table.sort, utf8.offset, math.type, math.min

-- The start-up screen never has the network: the store keeps what was fetched last.
if session.state ~= "locked" then return end

local RETRY = 120     -- seconds before a fetch that failed is tried again (or its every, if sooner)
local MAX_KEYS = 16   -- entries a source fetched once per setting keeps
local MAX_WHY = 200   -- characters of an error
local PER_ROUND = 8   -- fetches one check makes; the rest wait for the next, 30 seconds later

local function cut(s, n)
  if type(s) ~= "string" then return s end
  local ok, at = pcall(offset, s, n + 1)
  if ok and at then return s:sub(1, at - 1) end
  return s
end

-- The table one fetch writes: store.<id>, or its entry store.<id>[key]; made when `make`.
local function entry(src, f, make)
  local here = store[src.id]
  if f.key then
    if type(here) ~= "table" or here.checked ~= nil then
      if not make then return nil end
      here = {}
      store[src.id] = here
    end
    local e = here[f.key]
    if type(e) ~= "table" then
      if not make then return nil end
      e = {}
      here[f.key] = e
    end
    return e
  end
  if type(here) ~= "table" then
    if not make then return nil end
    here = {}
    store[src.id] = here
  end
  return here
end

local function walk(value, path)
  for _, step in ipairs(path) do
    if type(value) ~= "table" then return nil end
    if mathtype(step) == "integer" then value = value[step + 1] else value = value[step] end
  end
  return value
end

-- What a field keeps of the value its path found, or nil.
local function kept(field, value)
  local kind = field.kind
  if kind == "number" then
    if type(value) == "number" then return value end
    if type(value) == "string" then return tonumber(value) end
    return nil
  elseif kind == "text" then
    if type(value) == "string" then return cut(value, field.max) end
    if type(value) == "number" or type(value) == "boolean" then return tostring(value) end
    return nil
  elseif kind == "toggle" then
    if type(value) == "boolean" then return value end
    if type(value) == "number" then return value ~= 0 end
    if value == "true" then return true elseif value == "false" then return false end
    return nil
  end
  if type(value) == "table" and #value > field.max then
    local list = {}
    for i = 1, field.max do list[i] = value[i] end
    return list
  end
  return value
end

local function why_of(why, detail)
  local s = tostring(why)
  if detail ~= nil and detail ~= "" then s = s .. ": " .. tostring(detail) end
  return cut(s, MAX_WHY)
end

local function today()
  local t = date("*t")
  return time({year = t.year, month = t.month, day = t.day, hour = 0, min = 0, sec = 0})
end

-- Fetches one entry; false when the network is not to be asked again this round (it is offline or
-- busy).
local function get(src, f)
  local now = time()
  if f.error then
    local e = entry(src, f, true)
    e.checked, e.error = now, cut(f.error, MAX_WHY)
    return true
  end
  local res, why, detail = fetch(f.url, {headers = f.headers, binary = src.kind == "image" or nil})
  -- The store may have changed while the request was out.
  local e = entry(src, f, true)
  e.checked = now
  if not res then
    e.error = why_of(why, detail)
    return why ~= "offline" and why ~= "busy"
  end
  if not res.ok then e.error = "status " .. tostring(res.status) return end
  local kind = src.kind
  if kind == "http" then
    local data, bad = json_decode(res.body)
    if data == nil and bad then e.error = why_of("not JSON", bad) return end
    for _, field in ipairs(src.fields) do e[field.id] = kept(field, walk(data, field.path)) end
  elseif kind == "rss" then
    local feed, bad = rss_decode(res.body, {max = src.items})
    if not feed then e.error = why_of("not a feed", bad) return end
    local items = {}
    for i, it in ipairs(feed.items) do
      items[i] = {title = it.title, link = it.link, date = it.date, summary = cut(it.summary, 300), image = it.image}
    end
    e.title, e.link, e.items = feed.title, feed.link, items
  elseif kind == "calendar" then
    local from = today()
    local cal, bad = ics_decode(res.body, {from = from, to = from + src.days * 86400, max = src.items})
    if not cal then e.error = why_of("not a calendar", bad) return end
    local events = {}
    for i, ev in ipairs(cal.events) do
      events[i] = {summary = ev.summary, location = ev.location, start = ev.start, finish = ev.finish, all_day = ev.all_day}
    end
    e.name, e.events = cal.name, events
  else
    local value, w, h = picture(res.body, src.size)
    if not value then e.error = why_of("not a picture", w) return end
    e.picture, e.width, e.height = value, w, h
  end
  e.updated = now
  e.error = nil
end

local function due(src, e)
  if not e or type(e.checked) ~= "number" then return true end
  local wait = src.every
  if e.error ~= nil then wait = min(wait, RETRY) end
  return time() >= e.checked + wait
end

-- A source fetched once per setting keeps at most MAX_KEYS entries: those the screen uses now, then
-- the most recently tried.
local function prune(src, used)
  local here = store[src.id]
  if not src.keyed or type(here) ~= "table" then return end
  local keys = {}
  for k in pairs(here) do keys[#keys + 1] = k end
  if #keys <= MAX_KEYS then return end
  local function tried(k)
    local e = here[k]
    return type(e) == "table" and type(e.checked) == "number" and e.checked or 0
  end
  sort(keys, function(a, b)
    if (used[a] or false) ~= (used[b] or false) then return not used[a] end
    return tried(a) < tried(b)
  end)
  for i = 1, #keys - MAX_KEYS do here[keys[i]] = nil end
end

local busy, again, force = false, false, {}

local function check()
  if busy then
    again = true
    return
  end
  busy = true
  repeat
    again = false
    local ok, problem = pcall(function()
      local left = PER_ROUND
      for _, src in ipairs(requests()) do
        local forced = force[src.id]
        local used, all = {}, true
        for _, f in ipairs(src.fetches) do
          if f.key then used[f.key] = true end
          if left > 0 and (forced or due(src, entry(src, f, false))) then
            left = left - 1
            if get(src, f) == false then left = 0 end
          elseif left == 0 then
            all = false
          end
        end
        -- A forced source not reached this round is forced again in the next.
        if all then force[src.id] = nil end
        prune(src, used)
      end
    end)
    if not ok then print("sources: " .. tostring(problem)) end
  until not again
  busy = false
end

every(30, check)
after(1, check)
on_instances(function() check() end)
-- A Feed value an address uses changed: those sources are fetched again at once.
on_change(function(keys)
  local any = false
  for _, src in ipairs(requests()) do
    for _, k in ipairs(keys) do
      if src.feeds[k] then
        force[src.id] = true
        any = true
      end
    end
  end
  if any then check() end
end)
)lua";

}  // namespace animelogon::backend
