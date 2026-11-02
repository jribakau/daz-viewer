// What the Wardrobe tab should open on when another panel sends a person there: the Material tab's
// link on a worn item's surface names the figure, the item and the surface, and the Wardrobe panel
// picks them up (and clears the request) once it is showing that figure.

export interface WardrobeRequest {
  prop: string
  /** A piece of the item ("i:3"): its row opens. */
  item: string
  /** The surface ("m:7"), or null for the row's first. */
  surface: string | null
}

export const wardrobe = $state<{ request: WardrobeRequest | null }>({ request: null })
