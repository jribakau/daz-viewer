// The dForce worker: one settle of every dynamic surface and collider (dforceJobs.ts).
import { serve } from './rpc'
import { dforceJobs } from './dforceJobs'

serve(dforceJobs)
