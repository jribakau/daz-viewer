#pragma once

namespace fv::app {

/// From now on a crash on any thread says in the log what it was, where (each frame of its stack as a module
/// and an offset in it, which the linker's map of figure_viewer.exe names), and on which thread, before the
/// process goes: an unattended run's (--smoke), whose log is all there is to read after it
void logCrashes();

}  // namespace fv::app
