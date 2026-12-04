// Put at the top of a web wallpaper's page by web.exe: the part of Wallpaper Engine's JavaScript
// interface AnimeLogon gives, and AnimeLogon's own. web.exe fills in the five @...@ values and
// calls the window.__animelogon_* functions from outside the page.
(function () {
  'use strict';
  var properties = @PROPERTIES@;
  var token = @TOKEN@;
  var fps = @FPS@;
  var language = @LANGUAGE@;
  var stored = @STORAGE@;
  var audioListeners = [];
  // How the page tells web.exe things, taken before the page can replace console.debug: one that did
  // would otherwise get no levels and take no clicks.
  var say = console.debug.bind(console);
  var loaded = false;

  // The page's localStorage, which AnimeLogon keeps between runs where Chromium keeps nothing: what
  // was stored last time is given back, and the whole of it is sent to web.exe a moment after each
  // change, at most once a second, for the parent to keep (protocol.h). The lock and logon screens
  // keep one for each wallpaper, the settings app's previews another. 5 MB, counted as browsers
  // count it, two bytes a character.
  (function () {
    var data = new Map(), keys = null, used = 0, timer = 0, sentAt = 0;
    var later = window.setTimeout.bind(window), cancel = window.clearTimeout.bind(window);
    var stringify = JSON.stringify, now = Date.now;
    var quota = 5 * 1024 * 1024 / 2;
    Object.keys(stored).forEach(function (k) {
      if (typeof stored[k] !== 'string') return;
      data.set(k, stored[k]);
      used += k.length + stored[k].length;
    });
    // A lone surrogate, which JSON would write as an escape web.exe cannot read, is kept as U+FFFD.
    function whole(s) { return typeof s.toWellFormed === 'function' ? s.toWellFormed() : s; }
    function send() {
      if (timer) cancel(timer);
      timer = 0;
      sentAt = now();
      var o = {};
      data.forEach(function (v, k) { o[whole(k)] = whole(v); });
      say(token + 'storage ' + stringify(o));
    }
    function changed() {
      keys = null;
      if (!timer) timer = later(send, Math.max(200, sentAt + 1000 - now()));
    }
    // What is still to be sent goes as the page closes.
    window.addEventListener('pagehide', function () { if (timer) send(); });
    var methods = {
      getItem: function (k) { k = String(k); return data.has(k) ? data.get(k) : null; },
      setItem: function (k, v) {
        k = String(k);
        v = String(v);
        var had = data.get(k);
        if (had === v) return;
        var next = used - (had === undefined ? 0 : k.length + had.length) + k.length + v.length;
        if (next > quota) throw new DOMException("Setting the value of '" + k + "' exceeded the quota.", 'QuotaExceededError');
        data.set(k, v);
        used = next;
        changed();
      },
      removeItem: function (k) {
        k = String(k);
        if (!data.has(k)) return;
        used -= k.length + data.get(k).length;
        data.delete(k);
        changed();
      },
      clear: function () {
        if (!data.size) return;
        data.clear();
        used = 0;
        changed();
      },
      key: function (i) {
        var n = Number(i) >>> 0;
        if (n >= data.size) return null;
        if (!keys) keys = Array.from(data.keys());
        return keys[n];
      }
    };
    // As a Storage behaves: its methods and length first, then the keys stored as its own properties,
    // so that localStorage.name, localStorage[name] = value, delete, Object.keys and JSON.stringify
    // all work as they do in a browser.
    var target = Object.create(window.Storage ? Storage.prototype : Object.prototype);
    function shadowed(p) { return p === 'length' || Object.prototype.hasOwnProperty.call(methods, p) || p in target; }
    var storage = new Proxy(target, {
      get: function (t, p) {
        if (typeof p === 'symbol') return Reflect.get(t, p);
        if (p === 'length') return data.size;
        if (Object.prototype.hasOwnProperty.call(methods, p)) return methods[p];
        if (!(p in t) && data.has(p)) return data.get(p);
        return Reflect.get(t, p);
      },
      set: function (t, p, v) {
        if (typeof p === 'symbol') return Reflect.set(t, p, v);
        methods.setItem(p, v);
        return true;
      },
      deleteProperty: function (t, p) {
        if (typeof p !== 'symbol' && !shadowed(p)) methods.removeItem(p);
        return true;
      },
      has: function (t, p) { return (typeof p === 'string' && data.has(p)) || p in t; },
      ownKeys: function () { return Array.from(data.keys()); },
      getOwnPropertyDescriptor: function (t, p) {
        if (typeof p !== 'string' || !data.has(p) || shadowed(p)) return undefined;
        return { value: data.get(p), writable: true, enumerable: true, configurable: true };
      },
      defineProperty: function (t, p, d) {
        if (typeof p === 'symbol' || !('value' in d)) return false;
        methods.setItem(p, d.value);
        return true;
      }
    });
    try {
      Object.defineProperty(window, 'localStorage', { configurable: true, enumerable: true, get: function () { return storage; } });
    } catch (e) {
      console.error(e);
    }
  })();

  function listener() { return window.wallpaperPropertyListener; }
  function call(name, value) {
    var l = listener();
    try { if (l && typeof l[name] === 'function') l[name](value); } catch (e) { console.error(e); }
  }

  // Wallpaper Engine's audio listener: 128 levels, the first 64 the left channel and the rest the
  // right, made as Wallpaper Engine makes them (webhost.h Hearing), every 31 ms and zeros when
  // nothing is heard (web.exe's Tend). The first one tells AnimeLogon to listen to what plays.
  window.wallpaperRegisterAudioListener = function (callback) {
    if (typeof callback !== 'function') return;
    if (!audioListeners.length) say(token + 'listens');
    audioListeners.push(callback);
  };
  // What AnimeLogon does not give: files picked at random from a folder.
  window.wallpaperRequestRandomFileForProperty = function () {};

  // Wallpaper Engine's media listeners: what plays, as the lock screen and its preview in the settings
  // app have it while the settings' Media switch is on (web.exe calls __animelogon_media with all of
  // it, webhost.h Playing, each time it changes). Each kind of listener is told when its part changes,
  // and once as it registers. Elsewhere -- the boot screen, the theme page's preview, a still being
  // drawn -- media is not given: the status listener is told so, as Wallpaper Engine tells a page while
  // its own setting for media is off, and the others are not called.
  var later = window.setTimeout.bind(window), stringify = JSON.stringify;
  var media = { enabled: false };
  var mediaListeners = { status: [], properties: [], thumbnail: [], playback: [], timeline: [] };
  function mediaPart(kind, m) {
    var text = function (v) { return typeof v === 'string' ? v : ''; };
    switch (kind) {
    case 'status': return { enabled: !!m.enabled };
    case 'properties':
      return { title: text(m.title), artist: text(m.artist), subTitle: text(m.subTitle), albumTitle: text(m.albumTitle),
               albumArtist: text(m.albumArtist), genres: text(m.genres), contentType: text(m.contentType) };
    case 'thumbnail':
      return { thumbnail: text(m.thumbnail), primaryColor: text(m.primaryColor), secondaryColor: text(m.secondaryColor),
               tertiaryColor: text(m.tertiaryColor), textColor: text(m.textColor), highContrastColor: text(m.highContrastColor) };
    case 'playback': return { state: m.enabled ? Number(m.state) || 0 : 0 };
    default: return { position: Number(m.position) || 0, duration: Number(m.duration) || 0 };
    }
  }
  function tellMedia(callback, value) {
    try { callback(value); } catch (e) { console.error(e); }
  }
  window.__animelogon_media = function (m) {
    var before = media;
    media = m && typeof m === 'object' ? m : { enabled: false };
    Object.keys(mediaListeners).forEach(function (kind) {
      if (kind !== 'status' && !media.enabled && !before.enabled) return;
      var now = mediaPart(kind, media);
      if (stringify(now) === stringify(mediaPart(kind, before))) return;
      mediaListeners[kind].forEach(function (callback) { tellMedia(callback, now); });
    });
  };
  [['status', 'wallpaperRegisterMediaStatusListener'], ['properties', 'wallpaperRegisterMediaPropertiesListener'],
   ['thumbnail', 'wallpaperRegisterMediaThumbnailListener'], ['playback', 'wallpaperRegisterMediaPlaybackListener'],
   ['timeline', 'wallpaperRegisterMediaTimelineListener']
  ].forEach(function (named) {
    var kind = named[0];
    window[named[1]] = function (callback) {
      if (typeof callback !== 'function') return;
      mediaListeners[kind].push(callback);
      later(function () { if (kind === 'status' || media.enabled) tellMedia(callback, mediaPart(kind, media)); }, 0);
    };
  });
  window.wallpaperMediaIntegration = Object.freeze({ PLAYBACK_STOPPED: 0, PLAYBACK_PLAYING: 1, PLAYBACK_PAUSED: 2 });

  // AnimeLogon's own: the parts of the wallpaper that take clicks (CSS pixels of the page).
  window.animelogon = Object.freeze({
    setClickableRegions: function (regions) {
      var out = [];
      (Array.isArray(regions) ? regions : []).slice(0, 32).forEach(function (r) {
        var x = Number(r && r.x), y = Number(r && r.y), w = Number(r && r.width), h = Number(r && r.height);
        if (isFinite(x) && isFinite(y) && isFinite(w) && isFinite(h) && w > 0 && h > 0)
          out.push({ x: x, y: y, width: w, height: h });
      });
      say(token + 'regions ' + JSON.stringify(out));
    }
  });

  window.__animelogon_spectrum = function (levels) {
    for (var i = 0; i < audioListeners.length; i++) {
      try { audioListeners[i](levels); } catch (e) { console.error(e); }
    }
  };
  window.__animelogon_pause = function (paused) { call('setPaused', !!paused); };
  window.__animelogon_properties = function (changed) {
    for (var k in changed) properties[k] = changed[k];
    if (loaded) call('applyUserProperties', changed);
  };
  window.__animelogon_fps = function (value) {
    fps = value;
    if (loaded) call('applyGeneralProperties', { fps: fps });
  };

  // Every property once the page has loaded, as Wallpaper Engine gives them, and the frame rate and
  // the language (Wallpaper Engine's name for the one AnimeLogon is shown in), which pages pick their
  // own words by.
  function start() {
    loaded = true;
    call('applyUserProperties', properties);
    call('applyGeneralProperties', { fps: fps, language: language });
  }
  if (document.readyState === 'complete') setTimeout(start, 0);
  else window.addEventListener('load', function () { setTimeout(start, 0); });
})();
