// The renderer, as the editor sees it: what draws the widget tree and gives back the keys.  dom.js installs the
// browser's; scemu's host its own.
//
//   start(tree)                  the editor's whole window: the shell, its regions named by id
//   page(nodes, keepScroll, place)  the page drawn anew in the region 'page', laid out on the grid (ui.js band,
//                                line); a framed page's pane (.tpane) kept where it was, or put at place { top, left }
//   place()                      where the page's pane is scrolled to, or null
//   drop(box, build, o)          build()'s nodes as a list over the page under a box (an element's, in the window):
//                                { close() }; it takes no focus, and a press outside it or Escape closes it
//   onResize()                   set by the editor: the window's size changed
//   dialog(build, o)             a modal dialog of build()'s nodes: { update(), close() }; o.cls, o.onClose, and o.at
//                                { x, y } in the window for a menu there, which a press outside closes; o.onKey(e)
//                                the keys first while it is open (true where it took one); o.notes: the computer
//                                keys play notes while it is open
//   title(text)                  the window's title
//   afterDrag(f)                 f run once no drag of a control is held (at once where none is)
//   onKey(e) / onKeyUp(e)        set by the editor: { key, ctrlKey, shiftKey, altKey, metaKey, repeat, typing,
//                                dialog, preventDefault() }; typing while a text box has the keys, dialog while one
//                                is open
//   onBlur()                     set by the editor: the window lost the keys (a key held then is never let go)

export const view = {};

export function install(impl) {
	Object.assign(view, impl);
}
