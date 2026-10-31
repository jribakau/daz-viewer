// The morph panel's search, filter and scroll position. The sidebar mounts a panel only while its
// tab is open, so they live here to survive a visit to another tab.

import type { MorphShow, MorphTab } from '../morphList'

export const morphUi = $state({
  filter: '',
  onlyActive: false,
  scroll: 0,
  show: 'all' as MorphShow,
  tab: 'shape' as MorphTab,
  /** The section picked in each tab; none is all of them. */
  sections: {} as Partial<Record<MorphTab, string>>,
  /** List the weak dials a tab leaves out. */
  showAll: false,
  /** The expression packs unfolded, by section. */
  expanded: [] as string[],
})
