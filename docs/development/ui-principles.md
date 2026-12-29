# UI Principles

These rules apply to Caliper App, Caliper Web and every instrument. They describe structure, not visual style. The visual direction is a dense technical workstation in the Sternbild palette. It has monochrome parchment on a warm night ground, square corners, and 1 px rules. Teal marks selection, focus, and live state, while bronze marks primary actions and plot highlights. Researchers can have denser panes than first-time users, but the rules hold at any density.

## Text

These rules apply to the text of the interface. [Documentation](code-conventions.md#documentation) in Code Conventions gives the title and text rules of the documentation.

- **No taglines or explanatory sentences in the UI.** Arrangement, icons and labels carry the meaning. Thus the UI has no pane subtitles, sentences beside controls, help lines or view footers.
- **Titles are Title Case noun phrases.** Window titles, pane titles and navigation entries have no article, no "Your", no question and no colon subtitle.
- **Labels are nouns or short noun phrases.** Examples are "Layers", "Learning rate", "step 1200" and "Validation loss".
- **Buttons carry no shortcut text.** Shortcuts are the platform standard ones, and menus and tooltips show them.
- **Legends are a symbol plus a noun.** For example, "■ train  ◆ test".
- **Things have names, never pointers.** Do not use "this item", "current", "here" or "selected" as a label. The open item has the same name everywhere: the header, the list, the point in a view, the legend and the table titles.
- **Tooltips show names and values only.**
- **Every mark in a view has a label or a key entry.** A line, ring or arrow with no label or key entry is unreadable to anyone who did not build it.

## Explanation

- **One on-demand place.** Explanation lives in a tour or behind an info icon beside a title, never on the surface.
- **A tour is data.** Each step names the region it describes, and the overlay outlines that region. Step text is a title and at most two plain sentences. The content lives in a file beside the instrument, so a developer can revise it without a code change and reuse it elsewhere.

## Layout

- **The subject of a view gets most of the window.** The thing under study takes the largest region. Controls and secondary panels sit beside it.
- **Panes are shares of the window, not fixed pixel sizes.** Each pane has a minimum that grows with the text scale and has no maximum. A larger window thus gives every pane more room.
- **A view's content fills its view.** A 3-D or 2-D view fits its content when it opens, when the window resizes and after the data changes. The fit does not jump.
- **Different questions get different tabs** and not more panes.
- **Caliper App chrome takes its own space.** The page bar, the status bar and the jobs tray are strips at the window edges. The panes fill only the space the strips leave. Nothing the app shows covers a pane unless the user opens it, as with a popup. A strip that comes and goes waits a moment before it takes its space and before it gives the space back, so the panes do not jump. If the user clears the finished jobs and no job runs, the jobs tray closes immediately.

## Window Regions

An instrument or live page has bars around its panels. Each bar has one purpose, and a new item goes into the bar with its purpose.

- **Page bar.** It holds the buttons that are core to the app, such as Home, Build, Run, Chat and Command. Run, Stop and Run Again have one place, and Stop is there while a run that the app started is live. The browser page has the same control. The page bar also holds the name of the page when no tab names it. A page bar without an item does not draw. After the browser page showed Stop, its page bar stays, because the instrument must not move when a run ends. It shows no reading of the run, the data or the agent.
- **Tab row.** It holds the instruments of the project and the choice between them. The browser page has the same row, and both windows have the same choice. It holds no control of the run.
- **Run bar.** It holds the state of the run, its last readings and its controls. It holds no instruction for an instrument, because the panel that takes the input shows it.
- **Status bar.** It holds facts about the machine, the connection, the session, the run, the page and the agent, in short form. A click on the run opens its launch log. It holds no control of the run.

In a narrow window, each item of the status bar shows whole or not at all, because a cut item can state another fact. The facts that do not change while a person works go first, and the items that ask the person to act go last. The fact that agents run commands without a card goes after all other items, because it tells the person what an agent does without a question. The items keep their places in the bar, and they go in this order:

1. The count of the sources, or of the views on the Live page
2. The count of the panels
3. The workspace, or the process of the script on the Live page
4. The renderer
5. The device
6. The fact that the layout is locked
7. The address of Caliper API with the open instrument
8. The note that the browser page also shows the unsaved changes
9. The measurements of a page, such as the frame rate of the Live page or the count of jobs
10. The agent
11. The connection with the script
12. The connection of a browser page with the app
13. The fact that the instrument has unsaved changes
14. The run, or the session of the Live page
15. The notice that a demo does not start or that the page is slow
16. The code of a refused change in build mode
17. The fact that agents run commands without a card

Home has another form. Its status bar shows the newest event at the left and the facts of the machine at the right.

The step of a run is the step that its newest data carries. A checkpoint holds the run at that step, and the step goes up only when the script goes on. A script that runs reports its step at most one time each second, thus the app raises that report to the newest step of the data that it received. The run bar, the status bar, the loading cards, Home and the run bar of the browser page show this one value. The Training Steps control of an instrument shows a different fact, which is the newest kept step of the history.

The app also counts the rate of the steps one time for each frame, from the newest arrivals of this step. The page bar and the status bar of the browser page use the code of the app window in `src/runtime/ui/window_bars.h`. The status bar of the page gets the device, the connection with the script and the agent from the app window as text, and only the page of the person gets them. It reads the rate from the snapshot, because the page gets the steps at another time and would show another rate. Data can arrive between two frames, thus each published frame raises the step to the newest kept step that it holds, and both windows show the step of the frame.

The title of a panel and a reading in the run bar show the step of their own data. The step that ends in a hold takes one snapshot of each view that the script calls in it. Thus a paused run, its newest loss and those views have the same step. The step of a finished run is the number of its updates, and its newest loss has a step that is one lower, because no batch measured the final model.

## Behavior

- **Open quietly.** Nothing plays or animates until the user picks something to look at.
- **One place to change each thing.** Every setting has exactly one control. Other panes display the setting and never change it.
- **Selection is linked.** When the user selects an item in any view, every other view marks the same item.
- **Complete data only.** A view shows a loading surface with its current stage until all of its data is ready, then draws everything at once. It never draws part of its data, and the window never freezes while it waits.
- **Complete frames only.** A view replaces one complete frame with the next, with no blank frame and no flicker.
- **Robustness over memory.** When a copy of data removes a lock or a race, the copy wins. A memory limit that forces a weaker design is a bug to fix, not a design input.
- **Direct interaction.** An instrument favors direct interaction with its data, such as a scrub that drives a linked view, over grids of buttons and plots.
- **Start screen.** The start screen follows the recent-list behavior of JetBrains IDEs, Visual Studio Code and Xcode. It keeps the recent list in one file in the app-data folder. A removal takes an entry off the list and leaves the files on disk.

## Color and Size

- **One color key across the whole app.** The same class or entity has the same color in every pane.
- **Annotation marks have their own color,** separate from the data classes.
- **Text scale is a setting.** It applies to fonts, metrics and pane minimums together.

## Layout Checks

- Lay out panes as plain rectangles, computed without ImGui, so tests can check the sizes without a window.
- Check every layout change with screenshots at two window sizes before you accept it, for example 2560 × 1440 and 1440 × 900 points.
- Treat ImGui runtime errors as failures in development builds.
