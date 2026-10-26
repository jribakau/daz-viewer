// What the Clothes tab should open on when another panel sends a person there: the Material tab's
// link on a garment's surface names the figure, the garment and the surface, and the Clothes panel
// picks them up (and clears the request) once it is showing that figure.

export interface ClothesRequest {
  prop: string
  /** The worn item ("i:3"). */
  garment: string
  /** The surface ("m:7"), or null for the garment's first. */
  surface: string | null
}

export const clothes = $state<{ request: ClothesRequest | null }>({ request: null })
