// When the runs of some clips begin in a scene's first minute, in seconds: what the renderer does with their rests, which
// come from a clip's id and its seed (scenegraph.cpp Local). The timeline of the Editor draws them as it works them out
// itself (app/web/src/editor/sheet.ts passesIn), so both are held to this table: scenekeys_tests.cpp and
// app/web/test/clips.test.mjs, which reads the text between the parentheses. Where the renderer is to place runs
// elsewhere, the table and the timeline change with it.
#pragma once

constexpr char kClipRuns[] = R"([
  {"id":"clip-1","length":"0.3","gap":"3-6","starts":[0.359722,5.893095,10.746088,15.471131,20.405529,25.21704,29.815175,34.427362,38.71267,44.567043,48.458512,53.10853,57.706991]},
  {"id":"clip-2","length":"0.3","gap":"3-6","starts":[0.258403,6.096335,10.562975,15.717252,20.545517,25.066459,29.334226,33.643899,39.584557,43.721853,48.34041,53.598475,58.890781]},
  {"id":"blink","length":"0.25","repeat":"once","delay":"1.5","gap":"0.5-4","seed":"12","starts":[2.841393,4.341294,7.805918,9.372469,12.865648,14.126607,17.818131,20.087596,21.773707,24.847646,27.413183,29.43141,32.045317,34.618281,37.256586,39.611466,42.448283,44.019328,47.07869,49.809097,52.064921,54.473786,58.188033,59.755504]},
  {"id":"swing","length":"1.2","repeat":"bounce","gap":"2-2.5","starts":[0.142412,4.747012,9.540465,14.004959,18.784569,23.293827,27.960793,32.617763,37.365749,41.928258,46.732474,51.223527,55.904984]},
  {"id":"even","length":"2","delay":"0.7","gap":"10","starts":[0.7,12.7,24.7,36.7,48.7]},
  {"id":"round","length":"7.5","starts":[0,7.5,15,22.5,30,37.5,45,52.5,60]},
  {"id":"there","length":"4","repeat":"bounce","delay":"3","starts":[3,11,19,27,35,43,51,59]},
  {"id":"one","length":"5","repeat":"once","delay":"2","starts":[2]}
])";
