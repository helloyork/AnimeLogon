// AnimeLogon's own program for what a component fetches (<fetch>, alc.h), run by the component's
// backend (backendruntime.h) in the same sandboxed state as the component's own script, before it. It
// is Lua so that it goes through exactly what a script's fetch goes through: the network process, the
// addresses the component declares; {Secret.<id>} are put in here, in the backend. The runtime gives
// it what is its own:
//   requests()   each fetch: {id, kind, every, items, chars, days, size, keyed, feeds = {<Feed module
//                id> = true}, fetches = {{key, url, headers} or {key, error}...}}, the addresses worked
//                out for the placements on the screen now
//   picture      picture(bytes, side), as a script has it
//   results      the fetches' part of the store block, by id, which no script of the author's gets
//   fits         fits(value): whether a result fits what the store keeps, and why not
// It writes each entry as alc.h says: {value, updated, checked, error}, under the id, or under the
// id and the key for a fetch made once per setting.
namespace animelogon::backend {

extern const char *const kSourcesScript;
const char *const kSourcesScript = R"lua(
local requests, picture, results, fits = ...
local fetch, json_decode, xml_decode, rss_decode, ics_decode = fetch, json.decode, xml.decode, rss.decode, ics.decode
local every, after, onInstances, onChange = every, after, onInstances, onChange
local time, date, sort, offset, mathtype, min = os.time, os.date, table.sort, utf8.offset, math.type, math.min

-- The start-up screen never has the network: the store keeps what was fetched last.
if Session.state ~= "locked" then return end

local RETRY = 120     -- seconds before a fetch that failed is tried again (or its every, if sooner)
local MAX_KEYS = 16   -- entries a fetch made once per setting keeps
local MAX_WHY = 200   -- characters of an error
local PER_ROUND = 8   -- fetches one check makes; the rest wait for the next, 30 seconds later

local function cut(s, n)
  if type(s) ~= "string" then return s end
  local ok, at = pcall(offset, s, n + 1)
  if ok and at then return s:sub(1, at - 1) end
  return s
end

-- The table one fetch writes: results[id], or its entry results[id][key]; made when `make`.
local function entry(src, f, make)
  local here = results[src.id]
  if f.key then
    if type(here) ~= "table" or here.checked ~= nil then
      if not make then return nil end
      here = {}
      results[src.id] = here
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
    results[src.id] = here
  end
  return here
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
  local kind, value = src.kind, nil
  if kind == "json" then
    local data, bad = json_decode(res.body)
    if data == nil and bad then e.error = why_of("not JSON", bad) return end
    value = data
  elseif kind == "text" then
    value = cut(res.body, src.chars)
  elseif kind == "xml" then
    local doc, bad = xml_decode(res.body)
    if not doc then e.error = why_of("not XML", bad) return end
    value = doc
  elseif kind == "rss" then
    local feed, bad = rss_decode(res.body, {max = src.items})
    if not feed then e.error = why_of("not a feed", bad) return end
    local items = {}
    for i, it in ipairs(feed.items) do
      items[i] = {title = it.title, link = it.link, date = it.date, summary = cut(it.summary, 300), image = it.image}
    end
    value = {title = feed.title, link = feed.link, items = items}
  elseif kind == "ics" then
    local from = today()
    local cal, bad = ics_decode(res.body, {from = from, to = from + src.days * 86400, max = src.items})
    if not cal then e.error = why_of("not a calendar", bad) return end
    local events = {}
    for i, ev in ipairs(cal.events) do
      events[i] = {summary = ev.summary, location = ev.location, start = ev.start, finish = ev.finish, allDay = ev.allDay}
    end
    value = {name = cal.name, events = events}
  else
    local pic, w, h = picture(res.body, src.size)
    if not pic then e.error = why_of("not a picture", w) return end
    value = {picture = pic, width = w, height = h}
  end
  local ok, why_not = fits(value)
  if not ok then e.error = why_of("too large to keep", why_not) return end
  e.value = value
  e.updated = now
  e.error = nil
end

local function due(src, e)
  if not e or type(e.checked) ~= "number" then return true end
  local wait = src.every
  if e.error ~= nil then wait = min(wait, RETRY) end
  return time() >= e.checked + wait
end

-- A fetch made once per setting keeps at most MAX_KEYS entries: those the screen uses now, then the
-- most recently tried.
local function prune(src, used)
  local here = results[src.id]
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
        -- A forced fetch not reached this round is forced again in the next.
        if all then force[src.id] = nil end
        prune(src, used)
      end
    end)
    if not ok then print("fetch: " .. tostring(problem)) end
  until not again
  busy = false
end

every(30, check)
after(1, check)
onInstances(function() check() end)
-- A Feed value an address uses changed: those are fetched again at once.
onChange(function(object, keys)
  if object ~= "Feed" then return end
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
