// The pose panel's search, filter, open groups and scroll position, and whether a click in the
// viewport in the Physics tab pulls (Physics mode) rather than picks a bone. The sidebar mounts a panel only while its
// tab is open, so they live here to survive a visit to another tab (as morphUi does).

export const poseUi = $state({ filter: '', onlyChanged: false, open: {} as Record<string, boolean>, scroll: 0, pull: true })
