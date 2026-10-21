// An image decode worker (decodeJobs.ts); the page runs several in a pool.
import { serve } from './rpc'
import { decodeJobs } from './decodeJobs'

serve(decodeJobs)
