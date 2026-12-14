# Changelog

What changed in each release of AnimeLogon, newest first. The setup programs are on
[Releases](https://github.com/helloyork/AnimeLogon/releases).

[中文](CHANGELOG.zh-CN.md)

## Unreleased

Changes merged into the develop branch for the next release.

### Added

- The Editor, a window of its own for making themes. **Create a wallpaper** in the theme library opens it. Work in it is kept as a project, a folder you can back up or copy, in Documents unless you choose another. A project starts from a picture, a video or nothing, or from a theme of your own with **Edit › New project from this theme** in the theme's menu. The Editor lists the layers on the left, shows the lock screen in the middle and the properties of what is selected on the right. It saves as you go. **Build theme** puts the theme in the theme library, and building again replaces it. A project can also be exported as a theme package (.altheme).
- Animated pictures (scenes) can be imported. Theme packages (.altheme) exported from the Editor can be imported on another PC with everything that moves in them, and **Import… › Theme › Animated picture (scene)** creates a theme from a scene file (.alscene). **Settings › Performance** has their quality, video memory limit and particle density. 1.2 and earlier can't import them.
- In the Editor, a new project can start from a layered Photoshop file (.psd or .psb): choose **Picture or PSD…** under **New project**. Its layers and groups become the project's, with their names, order, visibility, opacity and blend modes; masks, clipped layers, text and smart objects come as the pixels the file keeps of them. What can't be kept as it was, such as adjustment layers, layer styles and blend modes the Editor doesn't have, is listed when the project opens. RGB and grayscale files of 8 or 16 bits per channel are taken; a file in another color mode, such as CMYK, is refused with how to convert it.
- The Editor's home page has **Examples**: **Lake**, **Aurora** and **Snowy Forest**, three landscape photographs that move. Choose one to make a project of it, in the place set for new projects; its layers, masks and effects can all be changed. Everything in them is in the public domain (CC0), so themes made from them can be published.
- The Editor can make a picture move. **+** over the list of layers adds motion that is ready to use: hair in the wind, water, breathing, light rays, glow, drifting clouds, a slow camera, and petals, snow, rain, fireflies and more that fall or float. Every effect, such as ripples, blur, color adjustment and film grain, is under **Add effect…**. Pictures and fills can be added as layers of their own, which are moved, sized, turned, grouped and put in order on the stage and in the list. An effect covers the whole layer or one of five areas, whose edge can be moved.
- In the Editor, **Add effect…** opens every effect in the column on the right, in groups (motion, distortion, light, filters, particles, camera), each shown moving on the selected layer's own picture. Type to search by name in any of the app's languages; the arrow keys move between effects and Enter adds one, which a single undo takes back.
- In the Editor, **Water** looks like the surface of water: ripples that get smaller towards the horizon, reflections that break into rows, and glints where the picture is bright. Drag the line on the stage to where the picture has its horizon, and one of its two handles to tilt it; nothing above it moves. **Calm**, **Waves** and **Rough** set how strongly, and size, speed, direction and glints can be changed one by one. For scene authors, the scene format has the effect `water`.
- In the Editor, a figure that the edge of the picture cuts off stays joined to the edge as it sways, with effects and with bones, without gaps or streaks there, also in a group that has effects of its own, turned or not. Scenes are drawn the same way.
- In the Editor, a value can follow the sound that is playing, as smoothly as you set it to, change over time, or be exposed to whoever uses the theme: press the icon at the end of its row. What is exposed to them is shown under **Wallpaper properties** on the theme's page.
- In the Editor, **Exposed properties** at the bottom of the list of layers lists everything a theme's users can change. Drag to put them in order and into groups, name each one and each group in Chinese (Simplified and Traditional), English and Japanese, and choose to show one only while a switch is on or a choice has a value. One exposed property can change several values at once, a switch or a choice can show and hide layers and effects, and a theme can have up to 64. The theme page's preview under the stage shows the settings as the theme's users will see them; change one there, or under **Try it**, to see it on the stage without changing the project. For scene authors, the scene format has `<tr lang label/>` for names in other languages.
- In the Editor, hair, ribbons and clothes in a picture can be bent with bones. Select the layer, choose **Bones** over the stage and draw a line along a lock of hair: it sways at once, and the rest of the figure stays still. **Breeze**, **Wind** and **Gale** set how strongly, and the values below them can be changed one by one. The figure's torso can breathe, and its head sway. Joints can be moved, added and deleted, and **Weights** shows in colors how much of the picture goes with a bone, to be changed with a brush whose stroke the colors follow as it is drawn.
- In the Editor, one line drawn through hair painted in large parts of different colors, such as a lit part and a shaded one, sways all of it together, as it does hair of one color: in a strong wind the hair no longer creases where the colors meet.
- In the Editor, two or more lines drawn through one lock of hair, or through hair that hangs together, sway it as one: the hair between them bends evenly from one line to the next instead of creasing midway between them in a strong wind. Lines through separate locks still sway each on its own. Bones drawn before stay as they were until they are changed.
- In the Editor, where a lock of hair drawn with bones meets the still part of the figure, such as the body or a sleeve, the hair passes into it gradually: in a strong wind it no longer creases along that edge, and the figure stays as still as before. Bones drawn before stay as they were until they are changed.
- In the Editor, a character or anything else can be cut out of a picture as a layer of its own. Choose **Cut out** over the stage and click what you want, and with Alt held click what should stay behind; a brush and an eraser that keep to the picture's edges do the rest. **Cut out as layer** fills the background behind it, so the layer can move, have bones and stand in front of components. Where the edge of what is chosen is soft, as a brush leaves it, the layer keeps the picture's own colors there and exactly that softness. The same brush paints an effect's mask, where the effect shows: select the effect and choose **Mask**. With every brush, including the one for weights, Alt and dragging changes the size, Shift draws a straight line, and the right mouse button does the opposite. Holding the space bar and dragging moves the stage.
- When the Editor's window is narrow, the tools over the stage show only their icons; narrower still, what the chosen tool is set to, and then the other tools, move into the **⋯** menu at the end of the bar.
- The lock screen preview shows a project in the Editor with everything that moves in it.
- In the Steam version, a project can be published to the Workshop from the Editor with **Publish…**, beside **Build theme**. The theme is published with its layers, its fonts and the values you chose, and need not be in your theme library. Publishing again updates the same item, also from a copy of the project on another PC. For a project copied from one that was published, choose once whether it becomes a new item. Under **Published**, **Open project** opens the project an item was made from.
- In the Editor, components can lie between the layers of a picture that moves. The list on the left has them all in one order: drag a spectrum under a figure, and the figure covers it as her hair sways; drag a clock under falling petals, and the petals pass in front of it. The theme you create keeps its layers, and whoever uses it can move components to another place among them.
- In the Editor, **Undo** and **Redo** say what they take back: their tooltip names the step, such as Add “Snow”, and a short notice says what was undone or redone, also with Ctrl+Z and Ctrl+Y.
- In the Editor, positions and sizes of layers, and the sizes and speeds of particles, are shown and typed in pixels of the picture, as in an image editor. The arrow keys move a selected layer by one pixel, ten with Shift, and a number can be changed by dragging its name left or right.
- In the Editor, **Hair in the wind** and **Water** move nothing until you paint where the hair or the water is: the brush is in hand as soon as they are added, so that a face, a floor or pillars no longer move with them. **Light rays** come from the brightest part of the layer.
- In the Editor, particles added from **+** go behind the figure cut out of the picture, so that snow or stars no longer fall over a face.
- In the Editor, particles are no longer all alike: under **Variety and depth** on their panel, each takes its own size, opacity, speed, angle and spin from a range you set, and **Distance** spreads them from near to far, the far ones smaller, fainter and slower. **Focus** and **Blur** soften those away from the distance in focus, such as near petals large and blurred in front of small sharp ones. Petals, snow, rain and fireflies added from **+** start that way, and starlight and dust start as points of every size and brightness. For scene authors, `<particles>` has `size-random`, `speed-random`, `opacity-random`, `rotation-random`, `spin-random`, `distance`, `focus` and `defocus`; a scene that writes them needs this version, and scenes that do not look exactly as before.
- Particles can change over their lives along a curve, be born where a mask is bright, be carried about by eddies or turned in a whirl, and wear several pictures, one each. For scene authors, `<particles>` takes `<over-life property="size|opacity|color">` with keys, `emit="mask"` with `emit-mask`, `turbulence`, `turbulence-scale`, `turbulence-speed`, `vortex`, `vortex-center` and `vortex-radius`, and up to 8 pictures in `source`; a scene that uses them needs this version, and scenes that do not look exactly as before.
- In the Editor, a particle layer's panel has **Pictures**, **Over lifetime** and **Turbulence and vortex**. Particles can wear up to eight pictures, each particle one of them; their size, opacity and color can change along a curve with as many keys as you like over each particle's life; eddies carry them about and a vortex turns them. Under **Born at**, **Painted area** lets you paint where they are born with the brush, or pick one of the ready-made areas, and more are born where it is brighter.
- In the Editor, layers and particles have sixteen more blend modes, in the order image editors list them: Darken, Color burn, Linear burn, Lighten, Color dodge, Overlay, Soft light, Hard light, Vivid light, Linear light, Difference, Exclusion, Hue, Saturation, Color and Luminosity. Their colors come out as in Photoshop, and layers of a Photoshop file that use them keep them in a project started from it. For scene authors, they are values of `blend`, such as `blend="soft-light"`.
- In the Editor, a layer can be attached to another that has bones: right-click it and choose **Attach to**, or use **Attachment** in its properties. Attached to a bone, it moves and turns with that bone, as a hairpin does with the head; attached to the mesh, it bends exactly as the picture under it, as an eyelid or a blush has to. The layer stays where it is when it is attached and detached, keeps its own position, keyframes and effects and its place in the list, and can be moved on the stage at any moment. Particles, fills and groups can be attached too. For scene authors, every layer takes `attach="layer/bone"` or `attach="layer"`.
- In the Editor, every effect has **Mix**, how much of it shows over the picture as it was before the effect. Like its other values it can be given keys, follow the sound or be exposed to whoever uses the theme. For scene authors, every `<effect>` takes `mix`, 0 to 1, also one with a shader of your own.
- In the Editor, **Add component under all layers…** puts the component where the layers cover least of it, and says that it is behind them.
- In the Editor, the tools over the stage stay in their places: **Mask** and **Weights** are greyed out while there is nothing to paint, instead of appearing and disappearing.
- The Editor is laid out in docked panels: the tools across the top, the layers on the left, the stage in the middle, the properties of what is selected on the right from top to bottom, and the timeline under the layers and the stage. Drag the timeline's top edge to make it higher or lower, or fold it to its line of controls. Three buttons at the right end of the toolbar fold the layers, the timeline and the properties and bring them back, as do **Ctrl+B**, **Ctrl+J** and **Ctrl+Alt+B**; the Editor remembers how you left them. A layer's effects are no longer listed under it in the layers: its row shows how many it has, and they are stacked on the right as cards in the order they are applied, each unfolding to all its values and its mask. Drag a card by its handle, or use its **⋯** menu, to change the order. Under the stage, the Editor shows how long the graphics card takes for a frame and how much video memory the picture uses. What was called Area is now called Mask, and Motion is now called Effects.
- In the Editor, a layer's position, size, rotation, scale, opacity and blending are together in one **Transform** card at the top of its properties. Replacing its picture, or a fill's color, has a small card of its own, and its effects follow. The icon at the end of a value's row shows what the value is bound to and binds it: to the sound, to data such as the time of day, waking or the battery, to a wave over time, or exposed to whoever uses the theme. An effect's presets are a list at the top of its card, and each entry says what it sets: pointing at one shows it on the stage with your picture, and choosing one sets it as one step to undo. The names of values changed from their defaults are in bold, and each can be reset.
- In the Editor, the timeline under a picture that moves plays and pauses it, with the space bar from anywhere in the window: set the speed from 0.25× to 2×, drag along its ruler to any moment, step a frame back or forward (the buttons, or comma and period), and go back to the start with Home. Press the time shown to type one. The stage shows exactly the frame of that moment, and it stays there while you select and change things, which are shown at that moment.
- In the Editor, the space bar plays and pauses wherever you clicked last: on a layer, the properties, the toolbar or the stage. It no longer selects the layer under the focus. Held over the stage, it still lets you drag the view. After typing a number and pressing **Enter**, the keys work the Editor again without a click elsewhere.
- The Editor's home page and its **⋯** menu have **Tutorials**, which opens step-by-step tutorials on [animelogon.com](https://animelogon.com): a landscape that moves, a clock behind part of the picture, and a branch that sways in the wind. The pictures they use can be downloaded there.
- The Editor has keys for what it does most: **V**, **W**, **B** and **M** choose the tools, **1** to **6** the modes of the bones, **X** swaps brush and eraser, **H** shows or hides what is selected, **Alt+,** and **Alt+.** go to the keyframe before and after, **Shift+,** and **Shift+.** one second back and forward, **End** to the end, **F5** previews the lock screen, and **Ctrl+C**, **Ctrl+V** and **Ctrl+A** copy, paste and select layers. **F1**, or **Keyboard shortcuts** in the project's **⋯** menu, lists them all, and buttons name their key in their tooltips.
- In the Editor, keyframes are made and changed on the timeline. It lists the selected layer's animated values, grouped by layer, effect and bone, or every animated value in the scene, with a key at each moment the value is set: double-click a row to add one, drag keys to move them, drag across the rows to select several, hold Shift while dragging to stretch or squeeze them around the playhead, and press Delete to remove them. Ctrl+C and Ctrl+V copy keys to the playhead, also onto another layer, and right-clicking a key sets how the value changes towards the next one: **Auto**, **Smooth**, **Linear** or **Step**. In the properties, the diamond beside a value adds or removes a key at the playhead, and K adds keys for what is selected. With **Auto key** on, a value changed in the properties or a layer moved, sized or turned on the stage is keyed at the playhead. Drag the end of the ruler to make the timeline longer or shorter, which spreads the keys with it unless Alt is held, and the **Still** flag to choose the moment shown on a still picture of the theme. Values in a clip show the clip's runs and rests, and dragging a run's end changes the clip's length.
- In the Editor, the timeline can show its values as curves: switch between **Dope sheet** and **Curves** at the right of its controls, or press Ctrl+Tab. Each value is a curve in a color of its own against a scale of values; click a value's name to show only its curve (Shift or Ctrl to show several), press F to fit the scale to the keys selected and A to fit every curve. Drag keys in time and value, drag across the curves to select several, and double-click a curve to add a key. The keys selected show their handles: drag one to shape the curve, and the handle on the other side turns with it to keep the curve smooth, unless Alt is held, which breaks them apart; **Align handles** in the right-click menu joins them again. The right-click menu also sets **Auto**, **Smooth**, **Ease in**, **Ease out**, **Linear** or **Step**. Above the curves, the key selected can be typed in: its time, its value, and the influence and speed of the handles into it and out of it.
- In the Editor, **Bones** has a **Pose** mode: drag a bone, or the ring around its joint, to turn it, or choose **Move** to move it, and everything that hangs from it follows. With **Auto key** on, a keyframe is written at the playhead; the arrow keys turn or move the selected bone, K adds a keyframe, and **Reset pose** and **Reset all poses** take one bone or all of them back to rest. The panel on the right has the bone's rotation, offset, length and thickness, each with its keyframes.
- In the Editor, bones can be placed one at a time: choose **Single bone** under **Bones** › **Add** and drag from one end to the other. Any bone can be given another **Parent**, renamed or deleted. When a bone is deleted, what hung from it hangs from its parent, its keyframes go with it, and the weights are made again; a notice says what was lost and has **Undo**.
- In the Editor, the timeline lists bones the way they hang from one another, in the dope sheet and in the curves, and a bone's name there selects it for posing.
- In the Editor, a curve can rise and come back between two keys of the same value, as a breath or a sway does: drag a handle of either key up or down in **Curves**, or in a particle layer's curves over a lifetime. Handles stay as high as they were dragged when a key's value is changed, and a key added on such a curve leaves its shape as it was.
- In the Editor, a particle layer's curves over a lifetime are shown and edited as the timeline's curves are: drag keys and handles on the curve, and type the selected key's place in the life, its value and its handles below it.
- In the Editor, values that move together can be put in a clip: select their names on the timeline, right-click and choose **Move to clip**. A clip has its own length, repeat, delay and random interval, and everything in it plays at once, so that two eyes blink together every few seconds. The timeline shows each time a clip plays as a block, at the moments it really plays. Double-click a block, or press the button beside **Tracks**, to open a clip: the timeline then shows the clip's own time, and keys are added, dragged and typed there, as on the main timeline, in the dope sheet and in the curves; Esc goes back. **Clip properties** names a clip and sets its time, and with **Time source** a clip can follow the time of day or waking instead of the scene's time. With such a clip open, drag the playhead to see the picture at any time of day or at any moment of waking. Deleting a clip puts its values back on the main timeline.
- In the Editor, the timeline also lists what moves without keyframes: sways, waves, and values that follow the sound or data are shown as bars that say what they are, such as **Follows sound · Bass**, beside the keyframes where a value has both. Press a bar to change what the value is bound to. Search finds tracks by name, every layer can be collapsed at once, and scenes with hundreds of tracks stay quick.
- In the Editor, a value that follows the sound, data or an exposed property follows it along a curve. Press the icon at the end of the value's row: the input runs across, from silence to full volume or from 0:00 to 24:00, and the value runs up. Double-click to add a key, drag keys and their handles, or type the selected key's input and value. The line over the curve is where the input is now; drag it, or **Preview value**, to see the picture as it is at any volume or time of day. Choosing another input keeps the curve. A value exposed as it is gets a curve of its own with **Convert to a response curve**.
- In the Editor, the keyframes selected, of any number of tracks and layers, have a range bar along the ruler in **Dope sheet** and **Curves**: drag an end to scale them in time, or the middle to move them. **Align to playhead** in the right-click menu moves the first selected keyframe of each track to the playhead. What is dragged snaps to frames, the playhead and other keyframes; the magnet above the timeline turns that off, the arrow beside it chooses what to snap to and the frame rate (24, 30 or 60 fps, for snapping only), and Ctrl held while dragging turns it off for a moment.
- In the Editor, **Smooth loop** keeps loops seamless, on the timeline and in clips: a track with a second keyframe gets one at the end with the first one's value, changing either changes the other, and the curve runs through the end without a corner. The button above the timeline turns it off for what you edit next, and the right-click menu turns it on or off for the tracks selected. Projects you open are not changed by it until you edit a track.
- In the Editor, a value can have additive tracks: keyframes laid over what it already has, whether that is a fixed value, keyframes, a sway or a binding. Press the icon at the end of a value's row, or right-click its row on the timeline, and choose **Add additive track**. A value can have several, each with a name and a **Weight** that can have keyframes, follow the sound or be exposed; **M** mutes one and **S** plays it alone. The pen shows which track takes what you pose or drag on the stage, and **Curves** draws what the value comes to as a dashed line.
- In the Editor, **Convert to keyframes** turns a chain's sway, a wave, a random change, breathing or a slow camera move into a few keyframes with handles that move the same way and loop without a seam, in an additive track or in the main track, in a clip or on the main timeline.
- In the Editor, a chain of bones such as hair or a scarf can have **Physics**: turn it on in the panel of the bone, and the chain is drawn through the air after the body it hangs from, its tip later than its root, and settles without springing back. Choose **Long hair**, **Short hair**, **Scarf** or **Spring**, or set the stiffness, air resistance, gravity, inertia and wind. The result is kept as keyframes in additive tracks on the main timeline, loops without a seam, and is worked out again by itself when the animation changes; keyframes you have edited by hand stay until you press **Bake again**. The **Weight** can be exposed, so that those who use the theme set how strong it is.
- Themes can have layers: pieces cut out of the wallpaper, such as a character or a line of hills, that stand in front of components, so that a ring spectrum can be behind a character's head. The lock screen, the theme library, the Editor and previews show them, also in front of components that move or are being dragged. They come with a theme package (.altheme) that has them, and go with the theme when it is exported. A package with layers needs this version: 1.2 and earlier say it is not a valid theme package. For theme authors, the theme package reference describes `<layer>`.
- **Ring spectrum**: the center can be a picture you choose. Under Properties on the component's page, open **Center** and set **Content** to **Picture**.
- **Cover card**: the cover can be on the right of the words. Set **Layout** to **Horizontal, cover on the right**.
- **Clock**: the digits can crossfade as they change. Set **Effect** to **Crossfade** under Transition animation; **Duration** says how long it takes.
- For component authors, `alc check` and the editor warn of what is accepted and then not shown, and say what to write instead: a value without its unit in a style (`font-size: {Settings.size}`), an expression in a `style="..."` that can have no value or be true or false, a font's name without quotes, a field that does not exist (`{Time.txt}`), a picture that is not in `assets`, and a `<number>` whose slider cannot be put back to its default. Such a component is still accepted. For `!=`, `&&`, `||`, `!` and `?` in an expression, and for a setting's id with capitals, the error now says how it is written.
- For component authors, `alc builtin clock --lang en` prints a built-in component with its words in one language alone (`en`, `ja`, `zh-Hant`, `zh-CN`), about half as long as before. Without `--lang` it prints all languages as it did; saved to a file, its lines no longer end twice.
- For component authors, two more templates for `alc new`: `adjustable-clock`, a clock and date with a font, a weight, the date's place and text effects to choose, and `picture-ring`, a picture the person chooses with a spectrum around it.
- For component authors, ready-made text styles: `<textstyle id="title" label="Title"/>` in `<settings>` gives a text its font, weight, size, color, opacity, letter spacing, most width and the rest, and `extend="title"` on an element draws it that way, without settings or CSS of your own. `show` gives the text a switch, `without` leaves settings out, and settings written inside are added or take the place of the ready-made ones. `extend` now works on any element that holds text, and `extend:id={condition}` applies a group while the condition holds.
- The background plate of components that use the ready-made `<backdrop/>` can be filled with acrylic, clear glass, light acrylic, a gradient or a picture you choose, and have an outline with a color, a thickness and a glow, and a shadow. The ready-made text effects (`<texteffects/>`) can fill the text with a gradient. Both are on the component's page, under Properties. Until you change them, such components look as before.
- Every built-in component can blend with the wallpaper: set **Blend mode** on the component's page to **Overlay**, **Soft light**, **Screen**, **Multiply** or **Difference**. The whole component blends, its plate and its reflection too. Other components have it when they write the ready-made `<blend/>`.
- Built-in components can glow: on the component's page, open **Glow** under **Properties** and raise **Strength**, from a faint light to a dense one. **Range**, **Softness** and **Spread** set how far the light reaches, how evenly it spreads and how thick it starts, **White center** turns what glows white inside its colored light, like a neon tube, and the color of the light is the component's own or one you choose. In **Audio spectrum** and **Ring spectrum** the spectrum glows, whatever its style, and the center does not. It is off until you raise the strength. Every built-in component but **Gradient overlay** has it.
- For component authors, the ready-made `<glow/>`: named in `extend`, it makes a panel glow, or one element, a `<spectrum>`, `<img>`, `<svg>` or `<chart>`, with the same settings for the person.
- For component authors, `Time.format(pattern, language, zone)` writes the date and time by a pattern: `Time.format("MM.dd")` gives 12.07, and `Time.format("EEEE", "en")` gives Monday on a Chinese lock screen too. What is left out follows the clock settings. `alc check` warns of letters in a pattern that are no field.
- Clocks can write the date in another format and in a language of their own, whatever the clock settings say: set **Date format** and **Language** on the component's page. **Clock**, **Analog clock**, **Compact clock** and **Stacked clock** have both, with **Custom** for a format you write, such as `MM.dd EEE`; **Calendar**, **Date card**, **Flip clock**, **Word clock** and **World clock** have the language.
- For component authors, the ready-made `<datetime/>` gives a component **Date format** and **Language**: `Time.date`, the names of months and weekdays, AM/PM and the component's own translations follow them, with nothing more to write. `<backdrop around="content">` makes the plate take in what stands out beside the element, such as a unit placed past its edge.
- When a theme uses imported font files, **Export theme package…** can export them with it: tick **Also export font files**. They are saved next to the theme package under their font names, several of them in a folder of their own, and nothing already there is overwritten. The other person imports them under Settings › Fonts.
- **Audio spectrum** and **Ring spectrum** have more styles: **Blocks**, bars split into blocks like a level meter, and **Dots**, a dot at the tip of each band. The ring can also be a **Line** or a **Filled line** round the circle, like a halo: one even wave whose crests all swell together on a beat and settle when the music is quiet, travelling slowly round the ring. **Waves** sets how many crests (at 0 the line follows each band) and **Wave travel** how fast and which way the wave goes. **Track opacity**, under Properties › Spectrum, shows faintly how far each band can reach, or the blocks not lit. With **Gradient direction** set to **By height**, each block takes the color of where it is. The ring can turn slowly: turn on **Auto-rotate** and set its speed and direction. What is in the middle of the ring, the cover, a picture or a plain circle, is set under Properties › **Center**, and the switch on that row turns it off.
- The gradient of **Audio spectrum** and **Ring spectrum** can run over each shape by itself: set **Color direction** to **Across each shape**. A line then changes color across its own thickness, in a ring from its inner edge to its outer one, and every bar, however short, shows the whole gradient.
- Every list of colors can be **Bands** as well as a **Gradient**: switch above the color bar, drag the edges between the bands to change their widths, and click a band to change its color, up to five of them. This is for the spectrums, the gradient styles of clocks and text, gradient panels, and color layers in AnimeLogon Editor.
- For component authors, `<spectrum>` has `shape="ring"`, which draws any `mode` round a circle, the modes `blocks` and `dots`, the attributes `cells`, `track-opacity`, `spin`, `waves` and `drift`, and `gradient="own"`. `mode="ring"` still draws bars round a circle.
- Any component's entrance on the lock screen can start later: set **Delay** under **Entrance** on the component's page, in the theme page and in the Editor, from 0 to 60 seconds. Until then nothing of the component shows; then it comes in and its animations start. For component authors, every panel takes the attribute `delay`, which the person's value replaces, and a theme gives it as `p1.delay`.
- For scene authors, the scene format is now 3, and AnimeLogon writes every scene as format 3; it still reads format 2, which means the same there. A scene has a main timeline, `<scene length>` seconds long (12 unless it says), which `<keys>` without a `duration` follow, over and over. `<clips>` hold clips that several `<keys>` follow together, with their own length, repeat, delay and random rests, so that two eyelids blink at once; a clip can follow data or a setting instead of time, such as `clock.day` or `wake`, and so can `<keys by>`, which makes a curve of how a value follows an input such as `audio.bass`. `ease="auto"` runs smoothly through the keys without going past them. `<keys add="true">` add to a property instead of setting it, any number of them, each by a `weight` that can move. A node, a bone or the camera takes up to 64 motions, a `<keys>` up to 256 keys and a scene 8192, and `scene.xml` may be 512 KB. A scene that uses any of this needs this version.
- For scene authors, a key with `ease="bezier"` can write its two control points as `handles="x1 v1 x2 v2"` instead of `bezier`: `v1` and `v2` are amounts of the property itself, above this key's value and the next one's, so that a curve can rise and come back between two keys of the same value. `bezier` is as before. A scene that uses `handles` needs this version.
- For scene authors, a rig can have shapes, up to 16: an eyelid shut, a mouth open, each a set of points of its mesh moved from where they rest. `<shape id weight>` beside a layer's `<bone>`s shows that much of the shape, from 0 to 1, and motions inside it move the weight as any other property, so that a blink can follow a clip. The shapes move the points first and the bones bend them from there, so shut eyes turn with the head. `rig_preview` makes shapes from `shape` lines. A rig with shapes, and a scene that weighs them, need this version.
- In the Editor, the mesh that bones bend can be seen and shaped. With **Bones**, **Show mesh** draws its triangles over the picture and the vertices near the pointer. **Mesh** sets how dense it is and how far it reaches past the picture, and has a brush that paints where it is finer, such as round the eyes and mouth, and where nothing that sways moves, such as at the roots of the hair. The mesh is made again as you change these, in the same step, and shapes go over to the new mesh; a shape the new mesh can't keep is named in a notice with **Undo**.
- In the Editor, a layer with bones can have shapes, such as eyes closing or a mouth opening. With **Bones**, choose **Shapes**: add, rename, duplicate, mirror left and right, clear or delete them in the list on the right, and drag a shape's **Weight** to see it on the stage. Shape it with the deform brush (**Push**, **Smooth** and **Restore**, with size, softness and strength, and **Symmetric** to do the same on the other side), or lock the mesh and with **Vertices** select vertices with a rectangle and move, scale or rotate them. Each stroke or drag is one step to undo. A shape's weight is a property of the layer like any other: it can have keys, follow sound or data, or be exposed to whoever uses the theme. While the mesh is locked it stays as it is when the bones change, so shapes stay exactly as they were made.
- In the Editor, the eyes of a layer's picture can be marked for animating them. With **Bones** › **Shapes**, choose **Eyes** and drag a box round an eye, or round both: the Editor finds the top edge of the upper lashes, the lash line and the lower lid, and draws each as a curve with points to drag onto the picture's own lines (the arrow keys move a selected point). The list on the right names them left and right, and can detect an eye again or delete it. Each box and each drag is one step to undo, and the project keeps the lines.
- In the Editor, a figure's eyes can close and blink. With the lines of the eyes in place (**Bones** › **Shapes** › **Eyes**), press **Generate** under **Closing**: the eyeball, the eyelid and the lashes become layers in a group attached to the figure, so they stay on the face as the head moves, and both eyes blink every few seconds, now and then twice in a row. **Closed preview** shows the eyes closed on the stage only; the position and curve of the closed line, the thickness of the lashes and the skin fill can be changed. **Skin repair** paints on the eyelid, cloning from beside it or with a sampled color. The layers, shapes, clips and keyframes are ordinary ones to change, and **Regenerate** makes the pictures and shapes again while keeping the keyframes, the clips and the repairs. **Single layer** closes the eyes on the figure's own mesh instead, and is always used for eyes less than 8 pixels high.
- In the Editor, a figure's eyes can look about. With the lines of the eyes in place (**Bones** › **Shapes** › **Eyes**), turn on **Eye movement** under **Closing**: the Editor finds each iris and draws its outline, with handles to put it right, and **Generate** makes the iris a layer of its own between the eyeball and the eyelid, with the white under it filled in. The gaze rests, drifts a little and moves on at once, in a clip of its own; **Movement range** sets how far. Both eyes follow two values of the iris layer, **Gaze, horizontal** and **Gaze, vertical**, which can be given keys, follow the sound or be exposed to whoever uses the theme.
- In the Editor, while you paint a mask, cut out, paint the mesh or weights, or shape with the deform brush or vertices, a picture that was playing pauses at the moment you took the tool, so it no longer moves under the brush; the timeline shows which tool paused it. Press play to watch it move while you work. When you put the tool away, it plays on from where it is.
- A plug-in's picture can be made of layers, such as characters and the desks in front of them. The theme's page lists them with its components, and a component can be dragged behind, between or in front of them. Until you move one, a plug-in's theme looks as it did before. The plug-in has to support it. For plug-in authors, `<layers>` in `plugin.xml` names the layers, and the engine says with each frame how far they cover the picture.
- The themes in the theme library can be put in an order of your own: drag a card to another place, or press Alt and an arrow key while it has the focus. Favorites stay before the other themes, and each of the two groups has its own order. Wherever you choose a theme, the list follows it.
- In the Editor, a project under **Recent** has a menu, under the **⋯** button on its card or by right-clicking it: **Open**, **Rename…**, **Open in File Explorer**, **Copy path** and **Remove from list**. Removing a project from the list keeps its folder; opening the folder again lists it again.
- The settings page lists its groups on the left. Click one to go to it; the group you are reading is marked as you scroll.
- **Display language**, in Settings and on the page that turns AnimeLogon on for the first time, has a globe beside its name, and so has the language menu on the setup program's first page, so that it can be found when the app is in a language you do not read.
- In the Editor, what you have tuned can be kept as a preset of your own: choose **Save as preset…** in the menu of an effect, a particle layer, a chain of bones (its sway or its physics) or the camera. A preset keeps the values and everything that moves them, such as keyframes and clips, and a particle layer's pictures and curves over a lifetime; masks and areas stay with the picture they were made for. Your presets are listed under the built-in ones in **Preset** and shown on the stage as you point at them, and **Add effect…** has them in a group of their own, with moving thumbnails. **Manage presets…**, in the **⋯** menu there, renames, deletes and restores them, exports them to a file (.alpreset) and imports them from one; such a file can also be dropped on the Editor.
- A component's reflection can turn with the component: switch on **Rotate with component** under **Properties › Reflection** on the component's page. Off, as before, a turned component is mirrored straight down, up or to a side of the screen. For component authors, `<reflection/>` takes `turn="true"`.
- How strongly a folded reflection shows perspective can be set: **Perspective**, under **Properties › Reflection** on the component's page once **Fold angle** is not 0. 100% is as before; at 0 the far end is as wide as the near end, however far it is folded. For component authors, `<reflection/>` takes `perspective`.
- A component's reflection can slant to a side, as with light from the side: set **Slant**, from -60° to 60°, under **Properties › Reflection** on the component's page. It stays joined to the component's edge. For component authors, `<reflection/>` takes `skew`.
- A component can be tilted and is then seen in perspective, with its shadow, glass and reflection: set **Horizontal tilt** and **Vertical tilt**, up to 75° each way, under **Properties › 3D transform** on the component's page, and **Perspective** there for how strongly it shows. Its border in the preview tilts with it, and buttons and sliders work where they are seen. A tilted **Audio spectrum** is as wide as its **Width** says, up to four times the screen; a flat one is still no wider than the screen. For component authors, a panel's `<div>` takes `rotate-y`, `rotate-x` and `perspective`, and what it holds can read `Panel.tilted`. A theme with a tilted component needs this version to be imported.
- A component can be fitted to a wall, a screen or another flat surface in the wallpaper by its corners: on the component's page, choose **Corners** for **Set by** under **Properties › 3D transform**, then drag each of the four corners in the preview, or set where they are there. With **Fit reflection** on, the two far corners of its reflection can be dragged too, such as onto the floor. A component that gets wider goes on along the same surface and is not stretched. For component authors, a panel's `<div>` takes `plane` and `reflection-plane`. A theme with a fitted component needs this version to be imported.

### Changed

- On a theme's page and in the Editor, a component can be made larger than the screen, up to four times it each way, and placed partly past the screen's edges, which cut it off: a ring spectrum far larger than the screen behind a figure, say. A quarter of it, or of the screen once it is larger than the screen, stays on the screen. Before, a component grew no wider than the screen, and once larger than the screen it was centred on it whatever its place; a component already set that large now shows at the size and place it is set to. One that nobody made larger is still drawn smaller where it does not fit. On a display taller than wide a component still keeps within the screen's width. For component authors, a panel's `size` goes up to 200, and `offset-x` and `offset-y` from -500 to 500.
- A theme's page starts with its outline: everything on the lock screen, top first, over the background. Components are dragged to another place in it as before. In a theme with layers they can also go between the layers or under all of them, and a layer can be moved past components, but not past another layer. A new component goes on top of everything. **Background music**, **Wake transition** and **Greeting** are folded at first and say what they are set to.
- A theme made by someone else that you have changed has **Restore original version** at the top of its page. It removes all your changes, and can be undone.
- The Chinese texts of the settings program and the setup program, Simplified and Traditional, are worded more formally. English and Japanese are as they were.
- **Import…** has fewer choices: first **Theme**, **Wallpaper Engine** or **Component**, then, for a theme, a video or picture, an animated picture (scene), a theme package or a web wallpaper. The **New theme** dialog is gone: to use a wallpaper that is already in your library for another theme, duplicate a theme with **Edit › Duplicate…** in its menu and change the wallpaper on the new theme's page.
- While the display is off and the PC is not locked, as on a laptop with its lid closed, AnimeLogon no longer starts a plug-in, a scene or a web page to draw the still picture the next lock screen comes up on, so the graphics card is left alone. The picture is drawn 20 seconds after the display is back on. A lock before that comes up on the picture there was, and a plug-in whose light follows the time of day runs on from that light to the present one. For plug-in authors, the engine reference says when prepare mode runs.
- The programs are now always installed in `C:\Program Files\AnimeLogon`, about 60 MB, so that the lock screen is also there sooner when the PC starts for those who chose another drive. The drive chosen in the setup program, or with `--drive`, is the one for themes, wallpapers, components and what draws web wallpapers. Updating an installation on another drive moves its programs and leaves everything else on that drive.
- For component authors, a component can have up to 320 settings instead of 256, those of ready-made groups included.
- When a component can't be imported because it uses something this version of AnimeLogon doesn't have, the message says it may need a newer version. Before, it only said that the component's markup had an error.
- On a theme's page, in the theme library and in the lock screen preview, a blurred wallpaper that is a web page, a plug-in or a scene moves more smoothly.
- The settings app no longer stops responding for a moment each minute while the theme library draws the pictures of the themes again with the new time. They are drawn in the background, and each card keeps its picture until the new one is ready.
- The lock screen can be previewed at an upright 9:16 as well: press the arrow beside **Preview lock screen**. A 1280 × 1024 display is called 5:4, no longer 4:3.
- **Discover** is at the right end of the settings app's top bar in every version, not only the Steam version. **Create a wallpaper** there opens the Editor. Without Steam, the page shows a line of news, sometimes with a button, such as one to AnimeLogon's page in the Steam store once there is one.
- In a theme's menu, in the theme library and on the theme's page, **Duplicate…**, **Rename…**, **Credits…**, the two exports, **Publish to the Workshop…**, **New project from this theme** and resetting are now under **Edit**. **Customize**, **Preview lock screen**, favorites, rotation and **Delete…** stay where they were.
- On a component's page, **Content** is open at first, as **Appearance** is.
- For scene authors, a `<wave>` or `<wander>` written before the `<keys>` or `<drive>` that sets the same property now adds to it, as the scene format always said, instead of being lost.
- For component authors, `Theme.next()` and `Theme.previous()` are gone: a component can no longer show another theme while the lock screen is up. Which theme is shown is the person's choice, in the theme library and the theme rotation. A component whose markup calls them no longer loads, and in a script they are an error on that line.
- In the Editor, with **Smooth loop** on, dragging a handle of a track's first or last keyframe turns the one at the other end with it, also in a loop of two keyframes, so that the loop has no corner. **Alt** breaks them apart; the **Smooth loop** button then turns yellow while that track is selected, and **Smooth loop** in the track's right-click menu lines them up again.
- In the Editor, a double click in **Curves** adds a keyframe wherever it is when one curve is shown, and on the nearest curve close by when several are.
- In the Editor, while eyes are framed, lined up or their skin is repaired (**Bones** › **Shapes** › **Eyes**), nothing above the layer is drawn, neither layers nor components, so that a petal or the clock is never in the way.
- In the Editor, while **Skin repair** is on, the stage is darker where the brush cannot change anything. A stroke that changes nothing is no longer a step to undo.
- In the theme library, a theme added to or removed from your favorites moves to its new place right away, not the next time the library is opened.

### Fixed

- In **Import…**, **Esc** closes the dialog after choosing **Theme** or going back as well, and the keyboard goes on from the choice that was made.
- In the Editor, the controls of every properties panel begin and end at the same two lines, and the numbers and sliders are of one width. The button that folds the timeline is no longer cut off in a narrow window.
- Two colors of a gradient can be dragged to the same place anywhere on its bar, which gives a sharp edge between them. At about half of the places, 33% among them, the whole gradient went back to its default.
- On a theme's page and in the Editor, zooming the stage with Ctrl and the wheel or a touchpad's pinch keeps the point under the pointer where it is, at any zoom and any display scaling; before, it slipped away, most of all when zooming out or near the stage's edges. Ctrl and + or − zoom about the pointer too while it is over the stage. The stage can be zoomed out to 20 %, where a component far larger than the screen shows whole, and moved until only a strip of it is left in view; Ctrl+0 shows it whole again.
- **Line width** of the ring spectrum's **Line** now changes how wide the line is, and **Line width** and **Area opacity** of **Performance chart** change its charts. Before, they had no effect.
- A layer of a scene placed by the **Screen** rather than the stage is where it belongs in the still picture too: before the scene starts on the lock screen, behind the sign-in box and in the theme library, on a display of any shape. Before, on a 21:9 display only a strip of it showed at the top, and on an upright one none of it. The still is drawn for each shape of display the theme is shown on.
- When the PC starts, AnimeLogon covers the sign-in screen sooner, so that the PIN or password box is seen for less time before the lock screen, or not at all. Before, its service was among the last that Windows starts.
- When Windows signs in automatically, without a key having been pressed on the lock screen, a plug-in that was working is no longer counted as having failed. Before, after three such starts in a row it could show only its still picture.
- A web wallpaper that starts with the PC has a minute to show its page, instead of 15 seconds, before that start is counted as failed and shows only its still picture.
- Opening AnimeLogon again a moment after closing it, while a busy PC is still ending it, no longer does nothing: the new window comes up once the old one has gone.
- When the browser component that shows AnimeLogon's windows (Microsoft Edge WebView2) ends unexpectedly, the window loads its page again instead of staying empty. A page that keeps ending is loaded again at most three times a minute; before, without end.
- The theme of a plug-in that draws characters in front of components no longer turns black on the lock screen when **Blur** is set for its wallpaper.
- A theme package made for a later version of AnimeLogon, from this version on, is said to need a newer AnimeLogon instead of not being a valid theme package.
- When a theme package, or a file in it, is too large to be imported, the message says which and how large it may be. Before, it only said that it was not a valid theme package.
- In the Editor, a spectrum or another component that moves no longer goes back to where it was for a moment after it is dragged.
- In components, a picture that fills a frame with a border meets the border. Before, a thin line of the frame's background could show between them, as round the center of the **Ring spectrum** with a border.
- In a component's styles, lengths in `em` go by the element's own font size also when its `style` sets another font size than the sheet. Before, what the sheet wrote in `em`, such as letter spacing, went by the sheet's font size.
- Components with a background plate and a reflection both turned on: the reflection begins at the plate's lower edge. Before, in the built-in components it began under the text and lay over the plate.
- **Word clock**: with the plate filled with **Light acrylic**, the time takes the **Light card text color** as the part of the day did. Before, it stayed white and could hardly be read.
- **Clock** with a background plate: the plate takes in AM/PM. Before, AM/PM stood partly outside it when the time was about as wide as the date.
- On the theme page, a component that moves, such as a spectrum, keeps its glass while you drag it, and a component you drag stays under the moving ones over it. Before, its glass was gone until you let go, and it lay over all of them.
- Pressing Esc while you drag, resize or turn a component on the stage puts it back where it was, with nothing left to undo. Before, the component was only deselected, and the change was kept when you let go.
- **Now playing** with **Icon before title** turned on: the background plate takes in the icon. Before, the icon stood partly outside it.
- Importing a font file that a theme was missing shows the theme in that font at once. Before, AnimeLogon's window went on showing the theme in the default font until it was closed and opened again.
- Under the stage of a theme or project, an upright display is called by its own proportions, such as 9:16. Before, every upright display was called 4:3.
- With **Span across displays**, the blurred wallpaper that the other displays show while you enter your password is blurred equally on all of them, whatever their height, and runs on past their edges. Before, each was blurred by itself, stronger on a taller one.
- With **Span across displays**, the lock screen shows every moment of a wallpaper that moves on all the displays at once. Before, now and then one display showed the next frame a moment before the other, so the picture was briefly cut where they meet.
- On a theme's page, Ctrl+Z and Ctrl+Y undo and redo also while the color picker is open, and each drag or key press in it is a step of its own, as on a slider. Before, they did nothing there, and everything changed in the picker was one step.
- On a theme's page and in the Editor, Ctrl+Z, Ctrl+Y and the other keys work right after something was chosen from a list in a panel. Before, they did nothing until something else was clicked.
- On a theme's page and in the Editor, Ctrl+0, Ctrl++ and Ctrl+- zoom the stage also right after a slider or a switch was used. Before, they did nothing until something else was clicked.
- Resizing AnimeLogon's window no longer starts a plug-in or a web wallpaper over again in the preview: it goes on where it was.
- On an upright display, or another narrower than 16:9, a component placed for a landscape display no longer runs off the left or right side, on the lock screen and in every preview. A large clock in the middle is drawn just small enough to fit and stays in the middle; a clock in a corner moves in a little so that its AM/PM is not cut off. Components that fit, and those you placed partly past a side on purpose, are where they were. Before, part of the clock was cut off there.
- A plug-in's music and voice on the lock screen play on the device chosen in **Output device** under Settings › Sound, as AnimeLogon's own sound does. Before, they always played on Windows' default output: with speakers chosen there and headphones as Windows' default, the plug-in was heard only from the headphones. While the chosen device is not connected, the sound plays on Windows' default output; AnimeLogon's own sound did not always go there before. A plug-in has to support the setting to follow it; for plug-in authors, the engine reference has a new section, Sound, on how a plug-in's sound follows AnimeLogon's sound settings, in this version and in earlier ones.
- With **Span across displays** on a wall larger than a 4K display, such as three 4K displays, a scene with components between its layers keeps moving on the lock screen. Before, it could stop a second or two after the lock screen appeared and show its still instead.
- With **Span across displays** on displays that leave a corner of the wall empty, such as three in an L or a landscape display beside an upright one, what a scene places at a corner of the display where there is no display is placed at that corner of the nearest display, on the lock screen, in its still and in the previews. Before, it was placed in the empty corner, where nobody could see it.
- In the Editor, a component under a layer, once selected, is what a drag on the stage moves, also right after a click on it. Before, a click and then a drag moved the layer in front of it.
- In the Editor, a line of bones drawn beside a figure or off the picture is refused with a message saying so. Before, it made bones that moved nothing.
- In the Editor, a layer cut out of a picture is named in the Editor's language.
- When the whole PC stops for a few seconds while the lock screen is up, as a virtual machine does while its host takes a screenshot of it, a scene or plug-in wallpaper goes on moving once the PC is back, and that lock is not counted as one it failed. Before, a scene stopped and showed its still picture, and after three such locks in a row only the still.
- In the Editor, with the background selected in the list of layers, the **+** menu names it over its effects, as it names any other layer, and the timeline shows the background's tracks. Selecting one of a layer's effects or bones also shows that layer's tracks.
- In the Editor, **Paint** under a particle layer's or a group's own **Mask** paints it with the mask brush. Before, it did nothing.
- In the Editor, the comma, period and Home keys step the stage's time and go back to its start whenever the focus is not in a text field, also after choosing a speed in the timeline or with the focus on one of its lists.
- In the Editor, the timeline's ruler keeps the length of the scene. With looping off, once the time passes the end it shows the stretch of that length the time is in, rather than growing to hundreds of seconds.
- In the Editor, an effect's card no longer shows the effect's internal type in grey after its name; pointing at the name shows it with the effect's kind.
- In the Editor, each entry in a list of presets, such as a glow's or a bone's wind, takes one line under its name at any window size; the list is as wide as its entries need.
- In the Editor, moving a component with the arrow keys is named “Move” in the undo history, as it is for a layer, rather than “Change”.
- In the Editor, **Apply to sibling bones** under a bone's **Sway** gives its sibling bones the same strength, period and keys of the sway and leaves each bone's own phase as it was. A message says how many bones it changed, and one undo, named for what was done, puts them all back.
- In the Editor, the panel opened with **Add component under all layers…** is titled so. Pointing at a component there shows it under the layers, partly covered by them as it will be, at the place it will take: its own place, or where it is still mostly seen if the layers would hide most of it there. One undo takes it away, moved or not. Before, it was shown over everything and could land in a far corner.
- In the Editor, opening **Add component under all layers…** no longer draws the components already there under the figure: only the one pointed at is shown under the layers.
- In the Editor, when the box of the selected layer, or of one pointed at in the list of layers, reaches past what is seen of the stage, as a cut-out layer's does once the camera pushes in, dashes along the edge of the view close it, so it no longer looks like a single line.
- In the Editor, the brush for weights shows beside its ring whether a stroke adds (+, red), takes away (−, blue) or smooths (∼), so it is not taken for the cross that draws bones.
- In the Editor's timeline, keys further on than the timeline shows are marked by an arrow at the end of their row, or in **Curves** where the curve leaves the view, which shows them when clicked; pointing at it says where they are, and for a run longer than the timeline, such as the camera's slow push-in, that it plays through on the lock screen while **Loop playback** in the Editor goes back to the start at the timeline's length.
- In the Editor, after a click on a button of the timeline, such as **Auto key** or **Loop playback**, the arrow keys move the selected layer again.
- In the Editor's timeline, the **Still** flag lands on whole and half seconds near them and otherwise on frames, shows its moment while it is dragged, and can be clicked to type the moment.
- In the Editor, undo names every change of how a value is bound the same way, whether to keys, sound, data, time or the theme's user: Change the binding of “Glow · Range”. Changes made inside a binding to an effect's value are named after the effect.
- A theme whose picture moves is no longer held at 30 frames a second, or shown as a still picture, because the PC was busy for a moment when the theme was built or imported: frames that come out slow are timed again, and the shorter time counts. A theme already held so is timed again when it is built again.
- For scene authors, layers that play the same Lottie animation no longer get in each other's way. Before, of two of the same size the second stood still on its first frame, and a layer without a `<slot>` could take the colors another one gives.
- In the Editor, on a theme's page and in the lock screen preview, a spectrum, a turning record or another moving component no longer slows down when it is large, and no longer slows the wallpaper down with it. A ring spectrum as large as a 2560 × 1440 display now moves at up to 60 frames a second in the lock screen preview, as it does on the lock screen, where it moved at 3 to 6. The components' frame rate set in Settings › Performance still applies.
- In the Editor, the keyboard follows the last click. After a click anywhere on the timeline, such as a track's name, **Delete** deletes the selected keyframes and never the layer and **Esc** returns from an open clip. After a click on the properties panel, the toolbar or the exposed properties, **Delete** no longer deletes the selected layer; after a click on the stage, the arrow keys move what is selected there instead of going through the list of layers.
- In the Editor, with the stage paused, changing a switch or a choice in **Theme page preview** (**Exposed properties**) redraws the stage right away.
- In the Editor, undo and redo select the keyframes again that were selected before and after the step.
- In the Editor, **Length** in a clip's properties takes **Alt+Enter** as the timeline's does: the keyframes stay where they are.
- In the Editor's timeline, the bars of values that move without keyframes round their numbers as the properties panel does, the last number of the ruler is no longer covered by the marker of the end, and in Chinese and Japanese there are no spaces around the name of the data a value follows.
- In the Editor's properties panel, Chinese labels that take two lines break between words.
- In the Editor, the tooltips of **Horizontal position** and **Vertical position** of an attached layer say what they are measured from: the layer it is attached to.
- A message at the bottom of AnimeLogon's windows no longer takes clicks meant for what is under it; only the button in it does. Before, for the seconds it showed, what was under it could not be clicked.
- For screen readers, the button that opens the list of fonts or of places is named in AnimeLogon's display language. Before, its name began with an English word in every language.
- In English and Japanese, the choice of a date's format and language that follows the clock ("Same as clock") fits its list and is no longer cut off.
- On the theme page, while you drag the knob that turns a component, its reflection is shown as it will be. Before, it turned with the component until you let go, and then leaned the other way.
- In the Editor, a figure whose breathing was turned into keyframes keeps its size while its weights, mesh, shapes or eyes are edited. Before, it was shown at twice its size there.
- Putting a component's **Rotation** back keeps the component where it is. Its center moved before when the component was held by a side or a corner of the screen.

## 1.2.1

Released 2026-12-07 · [Release page](https://github.com/helloyork/AnimeLogon/releases/tag/v1.2.1)

### Added

- A plug-in that failed three times in a row on the lock screen, and shows only its still picture since, can be started again: choose **Try again** beside it in Settings › Plug-ins, or on its theme's page.

### Changed

- With **Graphics card** (Settings › Performance) on **Same as Windows**, and nothing chosen for AnimeLogon in Windows' graphics settings, the card is now the one the main display is connected to. Before, Windows gave each program its own default: on some laptops with two cards the lock screen was drawn on the dedicated one, which woke up for every lock, while the settings named the integrated one. To keep the dedicated card, which draws a demanding plug-in or web page more smoothly, choose it under **Graphics card**.

### Fixed

- The lock screen shows as many frames a second as the display and the frame rate settings allow. Before, it showed at most half the display's refresh rate: on a 60 Hz display, a 60 fps video wallpaper or a plug-in's scene was shown at 30, and components' animations and the wake transition moved at half the rate too.
- **Mute while other audio plays**: with a plug-in's theme, a program that only listens to the sound output (a Rainmeter visualizer, a screen recorder) no longer mutes the plug-in's background music over and over, so that it kept cutting out or was hardly heard. Such a program is recognized after two mutes at most, with any wallpaper, and stays recognized on later lock screens while it runs.
- When Windows' own lock screen came up in front of AnimeLogon's, a plug-in waiting behind it was taken for one that had stopped drawing, and after three such locks only its still picture was shown. It now carries on once Windows' lock screen is dismissed.
- The page of a plug-in's theme no longer offers background music, which never played there: the plug-in plays the music, and the page says so.
- When another program turns Windows' own lock screen back on, so that it comes up in front of AnimeLogon's, AnimeLogon turns it off again within a few seconds. Before, **Enable AnimeLogon** had to be turned off and on. While AnimeLogon is turned off, Windows' lock screen is left as it is.
- With a graphics card chosen in Settings › Performance › Graphics card, or in Windows' graphics settings, everything AnimeLogon draws now stays on that card. Before, the settings app's own window, the components on a theme's page, the previews of scenes and plug-ins, the trial run when a scene or a web page is imported, and the still picture a plug-in draws between lock screens still used Windows' default card: on a PC with two, both were at work, or kept waking up, and the theme page stuttered. The settings app's own window moves to another card chosen the next time it is opened.
- The theme page is smoother. Components that move share one graphics device, instead of each making its own. Dragging a setting no longer restarts the program that draws a scene, a plug-in or a web page, once for the drag and again after it; and while settings are being tried out, the picture for the sign-in screen is drawn once they have been left alone for 10 seconds, not after every change.
- Opening the settings app right after closing it, with another display language chosen in between, could leave its window empty.
- A plug-in on a slow graphics card has more time before it counts as failed: 5 seconds instead of 2 without a new frame, and 3 seconds instead of 1.5 to take over the screen on waking.
- The page of a plug-in's theme says when the plug-in's sound will not play because **Play sound** is turned off in Settings, with a button that opens the setting, as other themes' pages do for their background music. It shows on the theme's page and beside the plug-in's own sound settings, as soon as one of its sounds is turned on.

### Upgrade notes

1. **Upgrade in place**: Run the new setup program to upgrade from 1.2, 1.1 or 1.0. Your themes, wallpapers and settings are kept. If you are upgrading from 1.1 or 1.0, also read the upgrade notes of the versions in between, below.
2. **The graphics card may change on a PC with two**: With **Graphics card** on **Same as Windows** and nothing chosen for AnimeLogon in Windows' graphics settings, the lock screen is now drawn on the card the main display is connected to, on many laptops the integrated one. If a demanding plug-in or web page is less smooth than before, choose the dedicated card in **Settings › Performance › Graphics card**.
3. **More frames take more power**: The lock screen now reaches the frame rate that is set, where it used to show at most half the display's refresh rate. To save power, choose a lower **Frame rate** in **Settings › Performance**.
4. **A plug-in that shows only its still picture**: If it stopped after three failures in an earlier version, choose **Try again** beside it in **Settings › Plug-ins**, or on its theme's page.

### Known issues

- The programs are not code-signed. If Windows shows "Windows protected your PC", select **More info › Run anyway**.
- Windows Spotlight is unavailable while AnimeLogon is installed.
- H.264 and HEVC video and AAC audio inside web wallpapers do not play; web wallpapers have no network access.
- Imported font files are read by the Windows font engine with system rights, so import fonts only from sources you trust.
- On a PC with a modest integrated GPU, a 4K video wallpaper or a theme with many components may fall short of the frame rate set; try a 1080p video or fewer components.
- The ARM64 version has run only in a virtual machine.

## 1.2.0

Released 2026-12-05 · [Release page](https://github.com/helloyork/AnimeLogon/releases/tag/v1.2.0)

### Fixed

- On the 1.1.0 lock screen, the audio spectrum and ring spectrum did not move with the sound. They do again.
- When the output device goes away during playback (a display's speakers as the display sleeps, a Bluetooth headset that disconnects, a USB sound card pulled out), the lock screen's sound carries on through the new output, and moves back once the device returns. With no output device at all, it tries again after 3 seconds, then 6, up to once a minute, so music carries on when a USB device is plugged back in.
- Now playing shows the media session that is actually playing, not the one Windows has selected (often a paused browser tab or a stopped player). While another session plays too, the one shown stays, and the lock screen's playback controls act on it. Between tracks, the last title and cover stay for up to 3 seconds instead of flickering.
- On a 5.1 or 7.1 output device, spectra respond to stereo sound as strongly as on a stereo device.
- **Mute while other audio plays**: a chat program whose chime happens to stop and start just as the background music gives way and returns is no longer taken for an echo of the music and ignored for good. Its calls still mute the music.
- A rotated component no longer shifts when its content changes size, such as a clock's digits each minute or its date being hidden: it turns about the point that holds it in place, the side nearest the edge or center of the screen. Rotating, resizing or moving a rotated component on the theme page leaves it where the preview showed it. A rotated component that is not centered on the screen moves after updating, the further the more it is turned (by about its own height when turned upside down); move or rotate it once to place it again.
- Dragging, resizing or rotating a component on the theme page follows the pointer from the start. One pressed right after the pointer reached it, or right after another change, no longer moves in jumps behind the pointer. Pressing a component again just after letting go of it carries on moving it instead of doing nothing. The preview no longer flickers for a frame as a drag starts and ends: the moved component, its frosted glass and a spectrum in it stay in place. The first drag of a component after the settings window opens no longer stalls for a moment, and the selection box and the component keep closer to a moving pointer.
- A web wallpaper no longer plays a moment of its sound straight to the default output as it starts, heard as a burst cut off mid-sound, whatever the volume, **Play sound** or **Mute while other audio plays**. Its sound now plays only as the settings say, on the lock screen and in the lock-screen preview.
- A web wallpaper's sound no longer crackles in its first second, on the lock screen and in the lock-screen preview.
- With a plug-in whose picture follows the time of day, the password screen behind the wake shows the room as it looks now, also when the light changed while the screen stayed locked (locked in the afternoon and woken at night, or locked overnight). It used to show the picture from before the lock, so waking the screen jumped from night back to daylight. The plug-in's engine has to support it.
- Uninstalling AnimeLogon also ends a program a plug-in left running on its own, such as a plug-in's transition into the desktop waiting on the sign-in screen after a restart or on another account's lock screen. It used to keep running and hold the plug-in's folder, which then stayed behind.

### Changed

- While the background music is what is heard, spectra and web wallpapers follow the track itself, whatever the volume settings, at volume 0 too. While the music gives way to another program, they follow that program's sound.
- The settings app's previews give way to other programs' sound too: while another program makes sound, the preview's background music, web wallpaper and plug-in fall silent within half a second, and come back over a second and a half once it has been quiet for a while.
- A plug-in's own sound follows **Settings › Sound**: silent while sound is off, and at the chosen volume. Its music fades out while another program makes sound; a character's speech carries on over it.
- A photo on the lock screen is kept in memory only as large as it is drawn, so themes with many photo frames use much less memory.
- The settings app's previews draw panels that move on their own (CSS animations and transitions) frame by frame, as the lock screen does.
- **Component data** page: fields are saved a moment after typing stops and when you leave them. Text typed at the foot of a list becomes an item without pressing Enter. Closing the settings window saves what the fields hold.
- A theme imported from Wallpaper Engine credits its Steam Workshop author, title and item. The theme library shows the credit, and you can change it.
- Resizing a component on the theme page is finer: dragging a corner changes its size by a tenth of a percent of the screen height instead of jumping in steps of half a percent, and the arrow keys in the **Size** field step by 0.1 (1 with Shift). The **Size** slider is spaced by ratio, so small components, which most are, take up as much of it as large ones.
- The theme page's preview zooms: hold Ctrl and turn the mouse wheel (or pinch on a touchpad) to zoom about the pointer, turn the wheel to move it up and down, hold Shift to move it across, or drag it with the middle mouse button. The zoom level is shown at the bottom right; click it or press Ctrl+0 to see the whole screen. Zoomed in, moving and resizing a component goes to 0.01% of the screen.
- On the theme page, double-click where components overlap to select the one underneath. Each further double-click, or click in quick succession, goes one further down, and from the bottom back to the top.
- **Background music** on the theme page takes several audio files: **Add audio files…** picks one or more at once, and the list lets you listen to each or remove it. Two or more play one after another in random order, never the same one twice in a row and every one before any plays again, and each lock goes on where the last left off. **Crossfade** also blends one file into the next. A theme exported with several files carries them all.
- While another app plays audio and the lock-screen preview's sound is muted for it, the preview says so beside **Turn sound off**.

### For creators and developers

- A theme's `<music>` may hold up to 32 `<sound ref name?>` instead of a `ref` (`music/<name>.<ext>` in a package), played in random order; settings.ini's `theme.<id>.music` takes up to 32 comma-separated library files. AnimeLogon 1.1.0 refuses a theme whose `<music>` holds `<sound>`s.
- A format 2 component can draw a picture from data (a photo, a cover, a fetched image) as a CSS background image.
- A spectrum's `stroke` written as a number is read as the line width instead of being refused as a colour.
- A plug-in can offer a colour setting (`<color>`) and a group of settings on a page of its own (`<group menu="yes">`), where switches with a picture show as tiles as they do on the theme page, and up to 128 settings instead of 32. `when` also takes `!$id=value`. AnimeLogon 1.1.0 refuses a plug-in that uses any of these. The plug-in contract's command gains `soundLevel` and `voiceLevel`.
- A plug-in part's unique choice can have options that several instances hold at once (`<option shared="yes">`), such as an "Automatic" beside each character by name: choosing one swaps nothing with the other instances. AnimeLogon 1.1.0 refuses a plug-in that uses it.
- A plug-in's engine can ask, as it draws the next screen's still, for that room to be drawn again after a while (`Status::prepareAgainMs`, at least 2 minutes). AnimeLogon draws it again while you use the desktop and bakes the sign-in background from it, so a plug-in whose picture follows the time of day no longer shows a still hours old at the next lock.
- A plug-in can bring components to the component library (`components/<name>.alcomp`), with the fonts their font settings default to. They are installed with the plug-in and again with each update, which replaces the earlier copy in place, so themes that use them keep them. The person adds them to a theme; the plug-in's own theme does not change. On the Components page they read "Installed with the plugin" and the plug-in's name, and the "Installed with a plugin" filter lists them. Uninstalling the plug-in takes those no theme uses.
- `parser` checks, lists and packs plug-ins. Source builds no longer make a separate `plugin_check`.
- `parser lsp` is a language server for components: problems as you type, completion, hover with descriptions from the component reference, go to definition, find references, rename, formatting, an outline, signature help and quick fixes. `alc lsp` starts it.
- Checking a component reports every problem at once, with its column. `parser shot` waits for the first request of each `<fetch>` before taking the picture.
- alc is installed with a PowerShell script (`irm … /install.ps1 | iex`) and updated with `alc update`, from GitHub or a mirror (`--mirror`, `ALC_MIRROR`). It is no longer published to npm. Each stable alc release carries a VS Code extension. `alc doctor` is now `alc info`.
- A panel's `rotate` turns it about the point of its box its anchor holds (the middle of its top edge for `anchor="top"`), not the middle of its box, so it stays in place as its content grows or shrinks. A centered panel turns as before.
- On the lock screen a plug-in's engine can write a fresh still when the light has moved on since the still the screen came up on (`--still-out` in host mode, `Status::stillSequence`, `stillRevision` and `stillRoom`). AnimeLogon takes it into the library and bakes the sign-in background from it before the wake. AnimeLogon 1.1.0 passes no `--still-out` in host mode, and an engine then writes none.

### Upgrade notes

1. **Upgrade in place**: Run the new setup program to upgrade from 1.1 or 1.0. Your themes, wallpapers and settings are kept. If you are upgrading from 1.0, also read the upgrade notes of 1.1.0 below.
2. **A rotated component that is not centered moves**: It now turns about the point that holds it in place, so after the upgrade it sits a little away from where it was, the further the more it is turned (by about its own height when turned upside down). Move or rotate it once on the theme page to place it again.
3. **Plug-in sound follows Settings › Sound**: **Play sound** is off by default. A plug-in that reads AnimeLogon's sound settings, such as Shittim Logon plug-in 2.1, is silent on the lock screen while it is off. If a plug-in theme has no sound after you update the plug-in, turn on **Settings › Sound › Play sound**. Earlier plug-in packages play as before.
4. **Themes and plug-ins made for 1.2 may not install in 1.1**: 1.1 refuses a theme with more than one background music file, and a plug-in that uses the new plug-in features, Shittim Logon plug-in 2.1 among them. When you share a theme, ask the other person to upgrade to 1.2.

### Known issues

- The programs are not code-signed. If Windows shows "Windows protected your PC", select **More info › Run anyway**.
- Windows Spotlight is unavailable while AnimeLogon is installed.
- H.264 and HEVC video and AAC audio inside web wallpapers do not play; web wallpapers have no network access.
- Imported font files are read by the Windows font engine with system rights, so import fonts only from sources you trust.
- On a PC with a modest integrated GPU, a 4K video wallpaper or a theme with many components may fall short of the frame rate set; try a 1080p video or fewer components.
- The ARM64 version has run only in a virtual machine.

## 1.1.0

Released 2026-12-04 · [Release page](https://github.com/helloyork/AnimeLogon/releases/tag/v1.1.0)

### Built-in components: from 5 to 42

The settings app includes 42 components. They cover time, astronomy, media, calendar and to-do, system status, text, pictures and decoration, and controls. All are rewritten in component format 2. The default look is a dark acrylic card. Names, settings and descriptions come in four languages.

#### Time and date (13)
- **Clock** (in 1.0): adds Date position (Above the time or Below the time). The date is above by default.
- **Compact clock**: Time, date and day of the week in one line, suited to a corner. AM/PM goes before or after the time, following each language's custom. Seconds and separators are configurable.
- **Analog clock**: An analog dial.
- **Flip clock**: Hours and minutes are printed on cards, with one digit per card or two digits per card. It can show seconds. AM/PM appears in small type in a corner. When a digit changes, you can choose the upper half flipping down, a fade, or a direct switch. The cards can be acrylic, light or transparent. Slit width, Slit color and Slit opacity adjust the line across the middle of the card.
- **Stacked clock**: Hours above, minutes below, in large two-digit type. It can be solid, outlined, gradient-filled or frosted, or outline only the minutes. The second line can be offset. A narrow column beside it shows the day of the week, the date and AM/PM.
- **Word clock**: Tells the time in words, in 简体中文, 繁體中文, 日本語 or English. It can read the clock face or speak colloquially (“quarter”, “half”, “in the morning”). Chinese and Japanese can be set vertically.
- **Date card**: adds Day of the week position (above or below).
- **Calendar**: The days of the month in rows of seven, with today marked in the accent colour. Whether the week starts on Monday or Sunday follows the lock screen language. Days of other months, the weekend colour and ISO week numbers are configurable.
- **Countdown** (in 1.0): When newly added to a theme, it counts down to the next 1 January by default.
- **Anniversary**: How many days have passed since a date, or how many days remain until the next anniversary. On the day itself it shows which anniversary it is. In a common year, 29 February counts as 28 February.
- **Time progress**: How much of today, this week, this month and this year has passed. It is calculated by the minute and rounded down. It can be shown as a progress bar or a ring.
- **Lunar calendar**: The Chinese lunisolar calendar date, the 24 solar terms and traditional festivals, checked against the Hong Kong Observatory's tables.
- **World clock**: Shows the time in 2 to 4 cities at once, and how far each is ahead of or behind local time. Cities are found by searching for a name.

#### Astronomy (2)
- **Moon phase**: Draws tonight's moon from the date and time, flipped left to right in the southern hemisphere. It shows the phase name and the illuminated fraction. It can show the date of the next full moon.
- **Sunrise and sunset**: The sun's position on an arc, and the sunrise and sunset times for the chosen place (in local time). Search for a city name, or enter latitude and longitude directly.

#### Media and music (6)
- **Now playing** (in 1.0): The icon, progress bar and time sit on one centre line. No card is drawn when nothing is playing.
- **Cover card**: An acrylic card tinted with the colours of the cover. The cover is larger and has a drop shadow. Below the progress bar are the time played and the time remaining.
- **Playback controls**: Previous, play/pause and next, with the current position and total length on either side, a draggable progress bar below and the title above. Scroll the mouse wheel over the play button to skip forward or back 10 seconds. When nothing is playing, it fades out or is hidden. It is not shown on the sign-in screen at startup.
- **Vinyl record**: The record label turns while music plays. When paused, it stops where it is and the tonearm lifts. It can be a single record, a record on a turntable, or a record sliding half out of its sleeve.
- **Audio spectrum** (in 1.0): adds Background plate.
- **Ring spectrum**: The spectrum bars form a circle. The middle can hold the cover, a solid circle or nothing.

#### Calendar and to-do (4)
- **Next event**: The next event in the signed-in user's calendar. Under the title are the start time and the place (in a few minutes, starting soon, in progress, tomorrow or a weekday, all day). It is not shown on the sign-in screen at startup.
- **Notifications**: A bell with an unread count badge. Below it are the application, time and title of the latest few notifications. It can show the body text. It appears only on the signed-in user's own lock screen.
- **To-do**: Write your to-do items on the Component data page and tick them off on the lock screen by tapping.
- **Note**: One note shared by the whole PC. Fill in its text on the Component data page. It can be paper, frosted glass or text only. After the text is changed, it shows the date of the change.

#### System status (8)
- **Battery** (in 1.0): No card is drawn on a PC without a battery.
- **Battery ring**
- **System monitor**: Usage of the processor, memory, graphics card and the disk Windows is on, shown as bars or small rings with a name and a percentage. The colour changes when usage is high. Items Windows cannot read take no space.
- **Performance chart**: Chart lines for the last minute of processor, memory and graphics card usage, one small chart for each, or all three lines in one large chart.
- **Network**: A connection icon (Wi-Fi in four signal levels, wired, mobile network, with a warning when there is no internet), the network name and the connection state.
- **Status bar**: A row of small icons: waiting for a restart to finish an update, notifications, Do not disturb, Caps Lock, input method, network, volume, battery. Each icon can be switched on or off on its own and takes no space when it does not apply.
- **Input status**: The current input language in a keycap-style box. A warning colour shows when Caps Lock is on. It is also shown on the sign-in screen at startup.
- **User card**: A round account picture (the initial of the name when there is no picture), the account name and a greeting. You can write the greeting yourself. The default is Welcome back. It is not shown on the sign-in screen at startup by default. Turn on Show a generic greeting on the sign-in screen to show a generic picture and Hello.

#### Text and greetings (4)
- **Greeting**
- **Text**: A large title with a small subtitle that you write. The title can be solid, outlined or gradient. Text beyond the maximum width is truncated, scrolled or wrapped.
- **Contact details**: One line, “If you find this computer, please contact me”, with a phone number, an email address and a line of custom text below it. Fill them in on the Component data page; there is one set for the whole PC. It is not shown when all three are empty. Suited to laptops.
- **Daily quote**: A line of classical Chinese poetry, a classical Japanese waka or English verse, by lock screen language (all public-domain works), with the author and source. The line changes every day, and each line appears once per cycle. You can also write your own lines on the Component data page, to show only yours or to alternate with the built-in ones every other day.

#### Pictures and decoration (3)
- **Photo frame**: Shows one photo you choose. The frame can be rounded, circular or Polaroid-style, tilted slightly by 3° by default. Nothing is shown when no photo is chosen.
- **Viewfinder**: Corner marks around an area whose size you can adjust. They can be plain corners, corners with a scale, or square brackets. A custom label and a slowly blinking red dot can be added at the top left. A crosshair can be added.
- **Gradient overlay**: One colour fading out from an edge of the screen. The extent is calculated as a share of the screen.

#### Controls (2)
- **Volume**: A speaker icon (tap to mute), a slider (drag, tap or scroll the wheel to set the system volume) and a percentage. It can show the output device name, and a second slider for the volume of the theme's background music. The slider can be pill-shaped.
- **Brightness**: Sets the brightness of the built-in display. It is not shown on a PC without a built-in display. The slider can be pill-shaped.

#### New default look
- Small information components are dark acrylic cards by default: the picture behind is blurred and more saturated, with a thin bright edge, a highlight along the top and a soft drop shadow. Large clocks and large numbers have no plate by default.
- Fill of the background plate has four options: Acrylic, Clear glass, Light acrylic and Solid.
- Every built-in component can turn on a reflection (off by default). Its direction, strength, fade length, spacing, perspective angle and blur are adjustable.
- Text effects: outline and glow. Gradient text keeps its shadow and glow.
- Automatic colours (when a theme is created from a wallpaper, and when the wallpaper is changed) change only the colours of the text and shadows. Cards are left as they are.
- The settings app's preview also draws the glass effect, and it changes along with a video or web wallpaper moving beneath it.

#### Languages
- Component names, descriptions, settings and text come in four languages: 简体中文, 繁體中文, English and 日本語. Clock language in Settings is renamed Lock screen language, and it also decides which language component text uses. When a component has no translation for that language, it is shown in the component's own language.
- Component cards in the Components page show the component description (up to four lines; hover to see all of it).
- When the lock screen language is English, Chinese characters in components are shown in Chinese letterforms, according to your Windows language list, instead of falling back to a Japanese font.

### Direct interaction on the lock screen

Buttons and sliders on the lock screen respond directly to taps and drags. You can skip a track, change the volume or brightness and tick a to-do without unlocking first. None of this wakes the lock screen to the password screen.

- **Settings › Components › Interactive lock screen content** (on by default): A click or tap on interactive content (a component's buttons, a web wallpaper with interaction turned on) carries out its action and does not wake the lock screen. When it is off, a click anywhere wakes the lock screen, as in 1.0.
- A click outside interactive content still wakes the lock screen. A swipe up from the bottom edge of the screen with touch or a pen always wakes it. Any key on the keyboard still wakes it.
- When the screen is off, the first key press or click only turns the screen on. It does not go straight to the password screen.
- The volume keys and media keys no longer wake the lock screen. They are passed straight to Windows to change the volume or control playback.
- Components can control playback (play, pause, skip, drag the position), change the system volume and mute, and change the brightness of the built-in display. Playback control is available only when the signed-in user locks their own account.
- A component can have several pages. It can take over a key (for example, to turn a card). All components together can take over a key at most once per lock. After that, any key wakes the lock screen as usual. Esc, F11, Fn, key combinations and the volume and media keys are never taken over.
- Components give feedback when the mouse hovers over them and when it is pressed.
- The lock screen preview in the settings app works like the real lock screen: you can press, hover and drag components. The battery, now playing (with title and cover), keyboard, account and network shown in the preview are real data from this PC.
- **Settings › Sound › Component sounds** (off by default): When on, components can play short sounds, such as key sounds and hourly chimes. Nothing plays while the screen is off.

### Theme rotation

Add several themes to a rotation list, and the lock screen changes theme automatically at a time interval, at every lock or by time period. The background of the sign-in screen changes with it.

- **Rotation list**: In the theme library, open a theme's menu and choose Add to rotation, or choose Add themes… in the rotation settings. The list can be reordered by dragging, and themes can be removed. With two or more themes in the list, rotation runs. No separate switch is needed.
- **When to switch**: At an interval (5 minutes at the shortest); every time the screen locks (the next theme is shown at the next lock or at startup); when a period begins.
- **Order**: In list order, or shuffled (each theme appears once, then the order is shuffled again).
- **By time period**: You can add several periods. Each has a start time, an end time and the days it repeats (every day, weekdays, weekends, or chosen days of the week). It can cross midnight, or run all day. Each period has its own list of themes: with only one theme, that theme is fixed; with several, they rotate within the period. Each time the period comes round, it carries on from where it stopped last time. Outside the periods, the main rotation list is shown (Other times).
- **The rotation bar at the bottom of the theme library**: When collapsed, it shows when the next switch is and which theme comes next. When expanded, you can manage the list. A separate Rotation settings page manages all the lists.
- Switching happens only while a user is signed in and the PC is not locked. The sign-in background for the theme switched to is prepared in advance.
- If you choose by hand a theme that is not in the rotation list, rotation pauses. Choosing the same theme again also counts as a manual choice.

### Sound: background music, greeting, crossfade

#### Background music
- The theme page has a new Background music section. The source can be Theme music, Wallpaper video audio or None, or Choose audio file… to use your own music. Each theme has its own volume.
- Background music plays up to the password screen and fades out when you reach the desktop. With several displays, only the background music of the theme on the main display plays.
- The lock screen preview in the settings app also plays the theme's background music.
- Video sound in Settings is renamed Background music. Mute while other audio plays still works.

#### Greeting
- The theme page has a new Greeting section. When it is on, each time you sign in or unlock and reach the desktop, one of the sounds you added plays at random, and the same one never plays twice in a row. Each theme can have up to 16 sounds. You can preview them, and the volume is set separately.
- **Settings › Sound › Greeting** is the main switch. Nothing plays while Windows is muted.

#### Sharing with theme packages
- A theme package can carry the background music and greeting sounds, which are packed in when you export. In an imported theme, the greeting is off by default. Turn it on in the theme page when you need it.

#### Loop crossfade
- When a video wallpaper reaches its end and returns to the start, the end fades out and the start fades in, and the video's audio crossfades in step, so the seam cannot be heard. A background music file does the same when it loops.
- The default is 1 second, the longest is 5 seconds, and it takes at most one third of a loop. Set to 0, it jumps straight back to the start, which suits a video that loops seamlessly by itself.

### Editing themes

- **Up to 64 components per theme** (8 in 1.0).
- **Rotation**: A component panel can be rotated. Drag the knob above the panel, and hold Shift for steps of 15°. You can also enter an angle in Coordinates. Glass, plate, spectrum and scrolling text all rotate with it.
- **Component order**: Bring to front, Bring forward, Send backward and Send to back. You can also drag the handle in the component list. A newly added component goes on top.
- **Adding components on the theme page**: A component list beside the stage can be filtered by category. When you hover over a component, the preview shows where it will be placed.
- **Photos**: Components such as the photo frame can use your own photos (PNG, JPEG, GIF, WebP, BMP; AVIF and HEIC also open once the Microsoft Store extensions are installed). A theme can use up to 16 different photos. When you remove or replace a photo in a theme and no other theme uses it, it is deleted from the PC at once. Undo brings it back. When you export a theme, you are asked whether to include the photos. If you do, everyone who receives the package can see them.
- **Focus**: When a wallpaper fills the screen with Fill but the screen and wallpaper have different proportions, click or drag in the preview to set a focus. Cropping keeps this point near the centre of the picture where it can.
- **Picking a colour from the preview**: Each colour and gradient stop has an eyedropper beside it. When you press it, the preview freezes (videos, web wallpapers and animations also freeze) and shows a magnified view of the pixels under the pointer. Click to pick a colour.
- **Automatic colours**: When you create a theme from a video or a picture, the colours of text and shadows are chosen from how light or dark the wallpaper is where the components sit. When you change the wallpaper later, any colour you have not changed by hand is chosen again for the new wallpaper.
- **Favourites**: Mark a theme as a favourite from the theme menu or with the heart icon beside the current theme. Favourite themes are listed first.
- **Export preview**: Export preview… in the theme menu makes a cover JPEG (under 1 MB) and a short 1080p video with the theme's sound, matching the lock screen. A theme that uses a plug-in wallpaper cannot export a preview.
- **Importing font files**: Choose Import font file… at the top of a component's font list. TTF, OTF and TTC are supported (up to 32 MB per file). The font search box matches any part of a name. The new **Settings › Fonts** lists all imported fonts and the themes that use them, and you can delete them. A theme package can carry the font files (choose to include them when you export).
- **Places**: Components that need a place (World clock, Sunrise and sunset and others) can search for a city by name (about 40,000 cities from GeoNames are built in, with names and time zones in four languages), or take latitude and longitude. The sources are listed under **Settings › About › Data sources**.
- **Redesigned properties panel**: Each section is shown as a card. Only the settings that the current options use are shown. Long labels wrap automatically. Adjustments is renamed Properties, and the panel's horizontal and vertical position is called Coordinates.
- The panel of any format 2 component can be moved, scaled and rotated, even if the component's author has not provided the settings for it.

### The Components page and the Component data page

The pages at the top of the settings app change from Themes / Discover / Settings to **Themes / Component data / Components**. Settings moves to a gear button at the right end.

#### Components
- Lists every installed component. By default, built-in components come first, by category, then imported components, by name. You can filter by category and by source (Built-in, Installed on its own, Installed with a theme, Installed with a plugin), search, and sort by name, date added or number of uses.
- On the right are the component's details: preview, author, description, permissions, the themes that use it, Add to theme… and delete.
- **Troubleshooting**: The component script's log and the most recent crash record can be viewed and copied. A script is disabled after 3 crashes or timeouts in a row, until the component is updated.
- When you delete a theme, components installed on their own are kept.
- Import… now first asks whether to import a **theme** or a **component**. Double-clicking an `.alcomp` component package file also imports it. When an import is refused, the reason is given in the display language, with details for the author.

#### Component data
- Some components need you to fill in content (to-dos, notes, contact details, your own quotes, server addresses, access tokens and so on). All of it goes on the Component data page. The left side lists the themes in the theme library, and the right side shows cards for that theme's components.
- The content of this page is **shared by all users of this PC and is also shown on the sign-in screen at startup**. A token you enter is stored encrypted and is not shown again after it is saved. Only the component's background script can read it.
- **Lock this page**: Once locked, opening this page needs administrator rights. This suits a PC shared by a family.

### What components can do now

- **Read personal information** (shown only when the signed-in user locks their own account): notifications in the notification centre, the next event in the calendar, whether Focus or Do not disturb is on, the account picture, and the album cover of what is playing. The data is read through Windows' public interfaces and is shown only on that user's own lock screen.
- **System status**: processor, memory, disk and graphics card usage; uptime; whether a restart is pending; network state, type, name and signal; Caps Lock and input method; system volume, mute, output device and brightness. The lock screen reads this data only when a component uses it.
- **Time zones and places**: A component can show the time in any time zone. Places come with a time zone and names in four languages.
- **Pictures and animation**: A component can show pictures and SVG, play GIF, APNG, animated WebP and Lottie animations, and draw charts.
- **Networking**: While the screen is locked, a component can fetch data from addresses it has declared (for example news headlines or calendar subscriptions), or connect to a WebSocket. It can also connect to programs on this PC (declared ports on `localhost`, `127.0.0.1` and `::1`). The main switch is **Settings › Components › Allow components to use the network** (on by default). When it is off, no component uses the network. **Components on the sign-in screen at startup never use the network.**
- **Permission review before installing**: When you install a component (or a theme that contains components) that reads personal information, controls playback or volume, takes over keys, plays sounds, uses the network, runs scripts or can be called by other programs, Review component permissions opens first and lists each item. For a component that uses the network, it lists every address and says it “may collect information through them”. The explanation the component's author wrote for each permission sits behind the “⋯” button. It is marked as the author's own words and kept apart from AnimeLogon's own explanation.
- **Isolation**: A component's scripts run in an isolated process and cannot reach your files or other applications. Networking also goes through a separate restricted process and can reach only the addresses the component declared. A component cannot turn the screen off.
- **Components cannot bring the lock screen down**: The lock screen is guaranteed to draw and to wake promptly on a key press. When components fall behind for 5 seconds in a row, the lock screen hides the few that take the longest for that lock. After waking, components stop computing, and the exit animation always stays smooth.

### Plug-ins

A plug-in can draw the whole lock screen with its own program, and can take over the sign-in screen after waking, for example with a character you can interact with. **A plug-in runs with the highest system privileges. Install only plug-ins you fully trust.**

- **Installing**: **Settings › Plug-ins › Install a plug-in**, or double-click an `.alplugin` file. Each plug-in is installed only once: the same version is skipped, a higher version updates in place and a lower version is refused. Installing a plug-in always asks for administrator rights separately.
- **Install warning**: It lists each point: the plug-in will Run with full privileges (as SYSTEM, which can reach and change everything on the PC), Read input on the sign-in screen (including passwords and PINs) and has an Unverified source (the name, version and author are all supplied by the plug-in, and AnimeLogon cannot verify them). You must tick I trust where this plug-in comes from to continue, and only then does the UAC prompt appear. Every update warns again.
- **Plug-in management** (Settings › Plug-ins): Each plug-in shows its version, size, install date, author (marked as the plug-in's own claim, not verified), the result of its last run, a switch that decides whether it runs, and View log, Update from file… and Uninstall…. A plug-in that errors on the lock screen 3 times in a row is paused and shows only a still picture until a new version is installed.
- **Integrity check**: Before each start of the plug-in's program, its files are checked against what was recorded at install time. If they have been changed, it does not start.
- **One plug-in, one theme**: Installing a plug-in creates a theme automatically. This theme cannot be copied or exported, and deleting it uninstalls the plug-in. A plug-in can bring its own themes, components and fonts.
- **Theme page**: Lists the options the plug-in provides. The preview is drawn live by the plug-in's program, and the character is shown in front of the components. In the lock screen preview, after waking you can see the sign-in screen the plug-in draws. There is a sound switch, and you can interact with the character using the mouse.
- **Sign-in screen widgets**: A plug-in can draw widgets on the sign-in screen that you can place, such as a character. The theme page has two pages, Lock screen and Sign-in screen. On the Sign-in screen page, widgets can be dragged and scaled like components. The same widget can be added several times, each with its own options.
- When a display is disconnected and then reconnected in its old layout, plug-ins and web wallpapers carry on playing and do not start again from the beginning.

### Lock screen, sign-in background and system

- **The sign-in background now uses each account's own lock screen picture**: The lock screen picture of a signed-in account is set to the current theme's picture, and Windows Spotlight is turned off for that account. If another program changes the lock screen picture, it is changed back within 1 second. After a theme change, a new background is made at once. When you turn off Enable AnimeLogon or uninstall, the lock screen pictures and Windows Spotlight of all accounts are restored: at once for signed-in accounts, and at the next sign-in for the others.
- **Keep the display on while locked** (Settings › Lock screen, off by default): Windows turns the screen off about 1 minute after locking. You can choose Always or Only when plugged in.
- **Return to the lock screen from the password screen** (Settings › Lock screen, Never by default): After waking, if there is no keyboard, mouse, pen or touch input within the time set, the lock screen picture is shown again.
- **Show the sign-in screen after a restart** (Settings › General, on by default): After a restart for a Windows update or other reasons, the PC no longer signs in automatically and then locks. It shows the sign-in screen first. When it is off, Windows' sign-in options decide. This is a system setting and is restored to its old value when you turn off AnimeLogon or uninstall.
- **Graphics card** (Settings › Performance › Graphics card): The default is Same as Windows, that is, the card chosen for AnimeLogon in the Windows graphics settings. You can also choose a card directly. The lock screen, the sign-in screen at startup and the settings app's preview all use it.
- **Install to another drive**: The setup wizard has a new drive choice. When installed on the drive Windows is on, the program is in `C:\Program Files\AnimeLogon` and the theme library is in `%ProgramData%\AnimeLogon`. When installed on another drive, the program and the theme library are both in `<drive letter>:\AnimeLogon`, and only administrators can change them. Removable drives, network drives, FAT32 and exFAT drives, and drives that BitLocker does not unlock automatically at startup cannot be chosen, and the wizard says why. A silent install can use `--drive <drive letter>`.
- **The settings window asks for administrator rights only once**: A settings window shows the UAC prompt once from opening to closing, and later imports, deletions and changes do not ask again. Installing a plug-in, and entering an administrator password from a non-administrator account, still ask each time. After the UAC prompt ends, the settings window comes back to the front.
- **Check for updates** (Settings › About, on by default, set separately for each account): When the settings window opens, it asks GitHub and GitCode whether there is a new version. Only the program name and version number are sent. When there is one, it says so and gives a download address that this PC can reach and that already has this version.
- **Diagnostic information** (Settings › About › Diagnostic information › Export…): Saves the version, system, displays, graphics card, services, the changes made to Windows, the exit codes of recent lock screens, settings.ini, the theme list and the end of the log as one .zip, to attach when reporting a problem. User names and account names in paths are removed. It contains no pictures or videos and is not sent anywhere.
- **WebView2 installs automatically**: On Windows 10 without the WebView2 runtime, the setup program installs it (this needs an internet connection, and Microsoft's signature is checked first).
- **Settings file protection**: When settings.ini cannot be read (for example, because another program has it open) or would grow beyond 256 KB, the settings window and the tray do not overwrite it. They show what was last read, undo the change and tell you. The setup program also does not overwrite a settings file it cannot read.
- **Uninstalling deletes data as well**: The settings, folders and sandbox configuration left in each account are all cleaned up. For an account that is not signed in at the time, the cleanup happens at its next sign-in.
- **Reporting security problems**: Report a security vulnerability privately through GitHub, or email security@animelogon.com (see SECURITY.md in the repository).
- File associations now include `.alcomp` (component packages) and `.alplugin` (plug-ins).

### Video import and performance

#### Importing video
- A suitable H.264 video is copied as it is, without re-encoding: the import is faster and loses no quality.
- 10-bit video (for example AV1) is transcoded on the graphics card, and no longer goes back to the processor for the whole conversion.
- Full-range (0–255) video shows its colours as in the original. Before, black and white were darkened or brightened. Full range is also kept when re-encoding.
- 60 fps WebM (VP9) video is transcoded at 60 fps and is no longer mistaken for 30 fps.
- Transcoding runs in a low-priority child process and no longer slows the PC. If the graphics driver crashes while encoding, transcoding switches to the processor automatically, and the import does not fail.

#### Performance
- **Wallpapers and components have separate frame rates, for three power states**: Settings › Performance › Frame rate has three columns, On mains power, On battery and Energy saver, and one row each for wallpapers and components. For wallpapers you can choose a number of frames, Match the display or Pause wallpaper (background music also stops while paused). Pause animation for components can be chosen only in Energy saver. Defaults: 60 frames on mains power, 30 frames on battery, and wallpaper and component animation paused in Energy saver. The Windows 11 energy saver switch is also recognised.
- **Components are redrawn only when needed**: A component is recomputed only when data it actually read has changed. A panel with no change reuses the image it last drew. Animations that only move, rotate, scale or fade are done when compositing, and no longer lay out and draw again on every frame. The lock screen's processor use drops a great deal as a result.
- The settings app starts faster: the theme library's thumbnails are read at startup, and a video's first frame is saved, so the video is no longer decoded again each time.
- Wallpaper blur across displays is continuous at the seam between screens, including screens stacked vertically.

### Web wallpapers

A web page can now be a lock screen wallpaper. A Wallpaper Engine web wallpaper can be imported directly, and so can any web folder that has an `index.html`. They are drawn live on the lock screen and on the sign-in screen at startup.

#### Import
- **Import from Wallpaper Engine**: The Wallpaper Engine dialog under Import… › Theme lists video wallpapers and web wallpapers together. The Type column says Web. You can choose several at once, and each becomes a new theme with a clock. Wallpapers of the scene and application types cannot be imported, and the dialog says how many there are.
- **Import from a folder**: Import… › Theme › Web wallpaper (folder), then choose a folder that contains `index.html` or `project.json`. The whole folder is copied into the theme library, so it does not matter if the original folder is deleted afterwards.
- On import, the page is first drawn in the background to make a still picture. If nothing is drawn within 15 seconds, the wallpaper's own preview image is used instead.
- On import there is an Interactive switch (off by default). You can change it later on the theme page.

#### Use
- The lock screen and the sign-in screen at startup first show the still picture. When the page is ready, the live picture fades in. The still picture is the first frame with content after the page loads. On the theme page, you can set what the preview shows now as the theme's still picture.
- **The wallpaper's settings appear as they are on the theme page**: The colours, switches, drop-down options, text and sliders defined by the Wallpaper Engine author appear in the Wallpaper section of the theme page. Labels are shown in the display language (when the wallpaper provides it), and a change takes effect in the preview at once.
- When a wallpaper asks for a picture, a video or a sound, you can choose your own file (pictures PNG, JPEG, GIF, WebP, BMP; videos MP4, WebM). The file is kept in the theme library.
- **Interactive**: When it is off, a click on the wallpaper wakes the lock screen. When it is on, a click goes to the wallpaper and does not unlock. Any key unlocks, and with touch or a pen you swipe up gently from the bottom of the screen. Components sit above the wallpaper, and a click on a component goes to the component.
- **Sound and music**: A web wallpaper that has sound plays it on the lock screen, following the switches and volume in Settings › Sound. A wallpaper that moves to music receives the sound as it does in Wallpaper Engine (left and right channels separate). On the lock screen and in the settings app's preview, it moves with the sound this PC is playing. When Show what's playing is on, a web wallpaper on a signed-in lock screen can also receive the title, artist, album, cover and progress of what is playing.
- What a page stores in localStorage is kept until the next time it is shown.
- When the screen is off or the preview cannot be seen, the page is frozen and uses no power. A web wallpaper does not keep the screen on and does not stop the PC from sleeping.
- When a web wallpaper cannot be shown on the lock screen, the still picture is shown instead this time. The theme page explains why and offers Retry. After 3 failures in a row, it is disabled and only the still picture is shown.
- A theme with a web wallpaper can be exported as `.altheme` to share (up to 1 GB).

#### Security
- The page runs in a sandbox that AnimeLogon starts for it: it **cannot use the network**, cannot read or write any file except its own, has its own desktop, and uses at most 3 GB of memory and half of the processor. The temporary files of each run are kept on the install drive and deleted when the run ends.
- Pages are drawn with the long-term support branch of the Chromium Embedded Framework (CEF). When a high-severity Chromium vulnerability that is being exploited in the wild is fixed in that branch, a 1.1.x patch release comes out within two weeks.

#### Limitations
- H.264 and HEVC video and AAC audio inside web pages do not play (CEF does not include these patented codecs). The import tells you how many such files there are, and the page is shown without them.
- There is no network access, so a wallpaper that depends on online content (online weather, online pictures and so on) cannot get that content on the lock screen.
- The still picture is drawn on the largest screen of the PC where it was imported. On a screen of a different size or scale, the size and position of text may jump when the live picture fades in.

### For creators and developers

#### Component format 2
- **ALC (HTML/CSS-like syntax)**: Each top-level `<div>` is a panel. Layout uses flexbox and inline text. CSS selectors, cascade, inheritance, `var()`, `calc()`, transitions, keyframe animations and enter/exit animations, `backdrop-filter` (including acrylic), `background-clip: text`, `line-clamp` and text scrolling are supported. An unsupported property is reported as an error on its line, with a hint on what to write instead.
- **Template syntax**: `{#if}`, `{#each}`, `{@const}`, `{#key}`, with expressions in Lua syntax. One evaluation has a cost limit, so that one component cannot hang the lock screen.
- **Scripts**: UI scripts and background scripts (Lua 5.4) each run in a sandbox process with a resource budget. A crash or timeout is written to the log, and after 3 in a row the script is disabled.
- **Data**: Built-in objects include `Time`, `Battery`, `Media`, `System`, `Network`, `Settings`, `Feed`, `Store`, `Fetch`, `Locale` and `Pointer`. `Time.at(time zone)` reads the time in any time zone. `<store>` and `<var>` declare component data and per-placement variables. `<feed>` declares content that the user fills in on the Component data page, including tokens that are stored encrypted.
- **Settings**: Settings can form a tree (sub-settings under a switch, settings under an option that show only when it is selected, grouped cards, and ready-made groups for Entrance, Shadow, Reflection, Backdrop and Text effects), with up to 256 items per component. There are `<place>` (search for a city) and `<picture>` (a photo the user chooses) settings.
- **Languages**: `<meta lang description>` gives the component's language and description. `<strings>` holds the translation table. Use `t()` and `Locale` in markup and scripts.
- **Networking**: `<fetch id type url every>` declares a data source and fetches json, text, xml, rss, ics and images. Written inside `<var>`, it is a variable that holds the result. It can also hand the result to a UI script to tidy with `handler={function}`. Scripts can use `fetch` and WebSocket. Network addresses (including local ports) must be declared in `<permissions>`. At install time they are checked against the public suffix list, and a wildcard such as `*.com` is refused.
- **Permissions and interaction**: `<permissions>` lists the capabilities a component needs, with a description for each that is shown in the install review. Also `<button>`, `<slider>`, pointer events, `<keys>` to take over keys, and multiple pages. Scripts can call built-in methods such as `Media.pause()` and `System.setVolume(0.4)`.
- **Other**: pictures, SVG, GIF/APNG/WebP/Lottie, `<chart>`, `<sound>`, ring spectrum. `<import file>` splits a component into several `.alc` files. `<meta paused>` declares how it pauses in Energy saver.
- **Working with other programs**: Once a component declares `<namespace>`, programs on the PC can call it with `animelogon.exe call <namespace> <action> <text>` and receive the events it sends with `animelogon.exe listen <namespace> <event>`.
- All 42 built-in components are written in format 2. `parser builtin <id>` lists their source.
- Component packages have the extension `.alcomp`, and the source file is `component.alc`. Format 1 components (`.xml`) from 1.0 can still be imported and used as before.
- `skills/animelogon-components` in the repository is a skill for AI coding assistants. It includes the complete format reference and the CSS property table.

#### alc: the component development command line
- `alc new`, `alc dev` (draws the component on the desktop the way the lock screen does, reloads automatically on save, with a debug panel beside it), `alc check`, `alc pack`, `alc shot`, `alc app`, `alc doctor` and more.
- alc uses the parser `parser.exe` in the AnimeLogon installed on the PC (installed by the setup program from 1.1), so what it accepts is exactly what your installed AnimeLogon accepts. **alc needs AnimeLogon 1.1 or later.**
- After 1.1, alc is released separately (npm package `@animelogon/alc`).

#### Web wallpapers
- A folder with an `index.html` is a web wallpaper. It is compatible with the Wallpaper Engine web wallpaper interface: the properties in `project.json` become settings on the theme page, and the page receives the values through `applyUserProperties` as usual. Audio listeners and media listeners are provided the way Wallpaper Engine provides them.
- To make a wallpaper receive clicks only in some areas, call `window.animelogon.setClickableRegions`. If it is not called, the whole wallpaper can be clicked when interaction is on.
- In a theme package, a web wallpaper is `wallpaper.alweb` (the web files `web.pak` plus the settings `settings.xml`). A theme package can be up to 1 GB. The format is described in the README and the theme package reference.

#### Plug-in interface
- The interface is fully public: the `.alplugin` archive, `plugin.xml`, the plug-in program's command line, shared-memory frame supply, the wake hand-over and sign-in screen widgets. The documentation is in `skills/animelogon-plugins` (in English). Contract version `1`.
- A plug-in can bring both an x64 and an ARM64 program. AnimeLogon runs the one that matches its own architecture.
- Building from source also produces `plugin_check`, which checks and packages plug-ins.

### Fixes and small improvements

- **All four problems left over from 1.0 are fixed**: On Windows 10 without WebView2, the setup program installs it automatically. 60 fps WebM is no longer turned into 30 fps. Across displays, blur is continuous at the seam of vertically stacked screens. When Display language is set to Same as Windows, it really follows Windows, and it no longer becomes English after you uninstall with your data kept and install again.
- When you press play/pause quickly several times on the lock screen, the interface keeps up and ends in the state of the last press.
- After a display change, the lock screen lays out again within 3 seconds.
- The keyboard hook used for waking runs at the highest priority, so Windows does not drop it for responding slowly.
- The lock screen covers the screen faster.
- A component that appears after the lock screen is shown (for example when the theme or the displays change) has the latest data as soon as it appears.
- A component's hover and press positions use the coordinates carried by the mouse event, so they no longer drift when the pointer moves fast.
- The audio spectrum and component animations are bound by the frame rate limit and stay in step with the video wallpaper.
- A copied theme can show any built-in component.
- Overflowing text ends with an ellipsis. Scrolling text keeps its original colour, outline, shadow and gradient.
- Names that are too long in drop-down lists and font lists are cut with an ellipsis, and hovering shows the full name. In the Japanese interface, the properties panel no longer pushes out of its column.
- Files named after Windows reserved device names such as con, nul and com1 are always refused in components and theme packages, with an explanation.
- Importing scene wallpapers is still closed in 1.1. Scene wallpapers imported earlier can still be shown and adjusted.

### Upgrade notes

1. **Upgrade in place**: Run the new setup program to upgrade from 1.0. Your themes, wallpapers and settings are kept. Adjustments you made to built-in components in 1.0 are migrated automatically, and positions and sizes stay the same.
2. **The clock, battery, now playing and countdown have a new default look**: The clock has no backdrop by default, and its date is above the time. The battery, now playing and countdown are acrylic cards by default. Options you changed in 1.0 stay as they were. To get close to the 1.0 look, turn on Backdrop for the clock and set Date position to Below the time in the component's properties. For the other three components, set Fill of the background plate to Solid. Text you had turned off individually in the 1.0 Parts list is shown again after the upgrade, except for the clock's three parts, the countdown's number of days and “Today”, the battery percentage and the title in Now playing. Examples are the countdown's “days”, the battery's time remaining and the artist in Now playing. You can turn them off under Content in the component's properties. The countdown's prefix and unit can only be turned off together (Prefix and unit).
3. **The upgrade adds two system changes, and the setup program does not ask again**:
   - Show the sign-in screen after a restart is on by default: after a restart for a Windows update, the PC no longer signs in automatically and then locks, but shows the sign-in screen first. You can turn it off in Settings › General.
   - The lock screen picture of a signed-in account is set to the current theme's picture, and Windows Spotlight is turned off for that account.
   - Both are restored when you turn off Enable AnimeLogon or uninstall.
4. **Some defaults have changed**: On battery, wallpapers and components default to 30 frames. In Energy saver, wallpapers (and background music) and component animation are paused by default, and the Windows 11 energy saver counts too (Windows may turn it on by itself when the battery is low). Interactive lock screen content, Allow components to use the network and Check for updates are on by default. All of these can be changed in Settings.
5. **Themes exported from 1.1 may not import in 1.0**: A theme that uses new features (web wallpapers, new built-in components, format 2 components, more than 8 components, focus, background music, greeting, fonts, photos and so on) shows “This theme needs a newer version of AnimeLogon” or “This file isn't a valid theme package (.altheme)” in 1.0. When you share a theme, ask the other person to upgrade to 1.1.
6. **To go back to 1.0**: Uninstall 1.1 first, then install 1.0. If you install 1.0 over 1.1, the system changes 1.1 made are not restored.
7. **Changing drives**: An upgrade does not change the drive. To move the program and the theme library to another drive, uninstall first (you can choose to keep your themes), then install again on that drive. The themes you kept stay on the original drive.
8. **The installer is bigger**: Because it includes the web wallpaper runtime for two architectures, the setup program is about 331 MB (1.0 was about 36 MB), and the web wallpaper runtime takes about 355 MB once installed. The last step of the installation warms up the runtime, so it takes a little longer.

### Known issues

- The programs are not code-signed. If Windows shows "Windows protected your PC", select **More info › Run anyway**.
- Windows Spotlight is unavailable while AnimeLogon is installed.
- H.264 and HEVC video and AAC audio inside web wallpapers do not play; web wallpapers have no network access.
- Imported font files are read by the Windows font engine with system rights, so import fonts only from sources you trust.
- On a PC with a modest integrated GPU, a 4K video wallpaper or a theme with many components may fall short of the frame rate set; try a 1080p video or fewer components.
- The ARM64 version has run only in a virtual machine.

## 1.0.0

Released 2026-11-15 · [Release page](https://github.com/helloyork/AnimeLogon/releases/tag/v1.0.0)

### New

- Redesigned settings app. A theme's page shows a preview on the left and its settings on the right; components can be dragged in the preview, snap to edges, anchors and other components, and resize from a corner.
- Display languages: 简体中文, 繁體中文, English and 日本語, following Windows by default.
- Setup and uninstall wizards. The setup program is a single file; nothing to extract.
- The default theme is a video of soft violet hills that comes with the setup program.
- System tray icon: click it to open the settings, right-click it to switch between recently used themes.
- Import video wallpapers from Wallpaper Engine, several at a time.
- Double-click a .altheme file to import the theme package.
- Wallpaper brightness and blur.
- Audio spectrum component that follows the sound the PC plays, and the wallpaper video's sound on the sign-in screen at startup. Style, direction, number of bands and a gradient of up to eight colours can be set.
- Components can show or hide each of their parts, and have a rounded background and panel opacity; the backdrop and shadow have a strength setting.
- Components can extend past the edge of the screen; the part outside is not shown.
- **Apply to other themes…** copies the current theme's components to the themes you choose.
- Multiple displays: **Other displays on the lock screen** is either **Wallpaper only** or **Clone**, which shows the components on every display, sized for its resolution. While Windows asks for the password on one display, the others show a blurred wallpaper by default; change it under **Settings > Displays > Other displays while signing in**. The settings show each display's name and position, and update when a display is connected or disconnected.
- **Mute while other audio plays**: the lock screen video's sound stays muted while other apps play audio.
- The lock screen preview shows the real battery level and what is playing.
- A pen or touch tap also wakes the lock screen.

### Changed

- Importing a video encodes it on the graphics card, which is faster and uses less memory; without a graphics encoder it uses the processor.
- Scene wallpapers cannot be imported for now. Scene wallpapers imported in 0.1.0-alpha still show and can be adjusted.
- The release is a single setup program instead of zips.
- The licence is now the Mozilla Public License 2.0. The component guide and its examples are under the MIT License.

### Fixed

- The lock screen no longer covers what Windows shows while shutting down, restarting or installing updates.
- When the lock screen program exits unexpectedly or stops responding, the Windows sign-in screen is shown.
- After the lock screen is woken, switching user shows the Windows sign-in screen in the new session instead of playing the video again.
- Importing a long, high-resolution video could fail for lack of memory.
- **Installed apps** shows the correct version.
- Opening the settings for the first time after installing no longer brings up "Windows protected your PC".
- Importing failed when the user folder had been moved with a directory junction.
- When an upgrade fails, the installed version runs again.
- The setup program loads DLLs only from the Windows system folder.
- The `licenses` folder in the installation folder now includes the licences of the npm packages used by the settings app.

### Known issues

- The programs are not code-signed. PCs with Smart App Control turned on may block the setup program.
- On physical PCs it has been tested on one desktop with NVIDIA graphics and two displays; AMD and Intel graphics and laptops have not been tested. The ARM64 version has run only in an ARM64 virtual machine. Windows 10 was tested in a 22H2 virtual machine.
- While AnimeLogon is installed, Windows Spotlight and lock screen widgets are unavailable, and the lock screen picture cannot be changed in Windows Settings. Turning off **Enable AnimeLogon** in the settings, or uninstalling, restores them.
- With **Span across displays** and wallpaper blur, the blur is not continuous across the seam between displays placed one above the other.
- A display connected through a different port or dock is treated as a new display, and the theme chosen for it alone no longer applies.
- Theme packages exported by 1.0.0 may not open in 0.1.0-alpha.
- The 繁體中文 and 日本語 text has not been reviewed by native speakers.

## 0.1.0-alpha

Released 2026-11-02, the first preview · [Release page](https://github.com/helloyork/AnimeLogon/releases/tag/v0.1.0-alpha)

### Features

- Shows a theme on the lock screen and on the sign-in screen at startup; a key press or click brings up the Windows sign-in screen
- Wallpapers: videos, pictures, and layered HLSL and Lottie scenes
- Widgets: clock (with styles and per-element adjustments), battery, now playing, countdown
- Theme library: apply, customize, import and export themes (.altheme)
- Multiple displays: a theme per display, or one spanning all of them

### Known issues

- The programs are not code-signed. Unblock the zip before extracting it; otherwise Windows shows "Windows protected your PC" (select **More info** > **Run anyway**), and may ask again when the settings are opened after installation. PCs with Smart App Control turned on may block them.
- Fully tested only in virtual machines so far. Physical PCs, multiple displays and ARM64 devices have not been tested much.
- While AnimeLogon is installed, Windows Spotlight and lock screen widgets are unavailable, and the lock screen picture cannot be changed in Windows Settings. Uninstalling, or turning off **Enable AnimeLogon** in the settings, restores them.
- **Installed apps** shows the version as 0.1.0.
