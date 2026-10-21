// A BVH worker for the path tracer (bvhJobs.ts); the page runs several in a pool.
import { serve } from './rpc'
import { bvhJobs } from './bvhJobs'

serve(bvhJobs)
