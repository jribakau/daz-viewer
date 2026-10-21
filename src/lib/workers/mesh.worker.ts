// The mesh worker: DSON mesh building, subdivision, skin weights and morph refinement (meshJobs.ts).
import { serve } from './rpc'
import { meshJobs } from './meshJobs'

serve(meshJobs)
