// The morph panel's search, filter and scroll position. The sidebar mounts a panel only while its
// tab is open, so they live here to survive a visit to another tab.

import type { MorphShow } from '../morphList'

export const morphUi = $state({ filter: '', onlyActive: false, scroll: 0, show: 'all' as MorphShow })
