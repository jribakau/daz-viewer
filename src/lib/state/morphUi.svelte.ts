// The morph panel's search, filter and scroll position. The sidebar mounts a panel only while its
// tab is open, so they live here to survive a visit to another tab.

export const morphUi = $state({ filter: '', onlyActive: false, scroll: 0 })
