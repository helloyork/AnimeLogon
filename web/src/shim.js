// Put at the top of a web wallpaper's page by web.exe: the part of Wallpaper Engine's JavaScript
// interface AnimeLogon gives, and AnimeLogon's own. web.exe fills in the three @...@ values and
// calls the window.__animelogon_* functions from outside the page.
(function () {
  'use strict';
  var properties = @PROPERTIES@;
  var token = @TOKEN@;
  var fps = @FPS@;
  var audioListeners = [];
  var loaded = false;

  function listener() { return window.wallpaperPropertyListener; }
  function call(name, value) {
    var l = listener();
    try { if (l && typeof l[name] === 'function') l[name](value); } catch (e) { console.error(e); }
  }

  // Wallpaper Engine's audio listener: 128 levels between 0 and 1, the first 64 the left channel,
  // about thirty times a second and zeros when nothing is heard (web.exe's Tend). The first one
  // tells AnimeLogon to listen to what plays.
  window.wallpaperRegisterAudioListener = function (callback) {
    if (typeof callback !== 'function') return;
    if (!audioListeners.length) console.debug(token + 'listens');
    audioListeners.push(callback);
  };
  // What AnimeLogon does not give: media sessions, files picked at random from a folder.
  ['wallpaperRegisterMediaStatusListener', 'wallpaperRegisterMediaPropertiesListener',
   'wallpaperRegisterMediaThumbnailListener', 'wallpaperRegisterMediaPlaybackListener',
   'wallpaperRegisterMediaTimelineListener', 'wallpaperRequestRandomFileForProperty'
  ].forEach(function (name) { window[name] = function () {}; });

  // AnimeLogon's own: the parts of the wallpaper that take clicks (CSS pixels of the page).
  window.animelogon = Object.freeze({
    setClickableRegions: function (regions) {
      var out = [];
      (Array.isArray(regions) ? regions : []).slice(0, 32).forEach(function (r) {
        var x = Number(r && r.x), y = Number(r && r.y), w = Number(r && r.width), h = Number(r && r.height);
        if (isFinite(x) && isFinite(y) && isFinite(w) && isFinite(h) && w > 0 && h > 0)
          out.push({ x: x, y: y, width: w, height: h });
      });
      console.debug(token + 'regions ' + JSON.stringify(out));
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

  // Every property once the page has loaded, as Wallpaper Engine gives them, and the frame rate.
  function start() {
    loaded = true;
    call('applyUserProperties', properties);
    call('applyGeneralProperties', { fps: fps });
  }
  if (document.readyState === 'complete') setTimeout(start, 0);
  else window.addEventListener('load', function () { setTimeout(start, 0); });
})();
