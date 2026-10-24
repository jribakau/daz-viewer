// The pose panel's search, filter, open groups and scroll position. The sidebar mounts a panel only
// while its tab is open, so they live here to survive a visit to another tab (as morphUi does).

export const poseUi = $state({ filter: '', onlyChanged: false, open: {} as Record<string, boolean>, scroll: 0 })
