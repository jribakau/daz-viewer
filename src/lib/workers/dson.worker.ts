// A DSON parsing worker (dsonJobs.ts); the page runs several in a pool.
import { serve } from './rpc'
import { dsonJobs } from './dsonJobs'

serve(dsonJobs)
