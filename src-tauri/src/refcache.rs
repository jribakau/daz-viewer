//! What each installed package's `.duf` files refer to, kept for the session. Reading the files
//! (most are gzipped) is what the dependency check costs; every install and uninstall asks it of
//! every package, and the answer only changes when a package is installed again. The check
//! against the content folders is cheap and not kept: those change under it.

use std::collections::{BTreeSet, HashMap, HashSet};
use std::sync::{Arc, Mutex};

#[derive(Default)]
pub struct RefCache {
    /// package id -> (the record's version, its references)
    map: Mutex<HashMap<String, (String, Arc<BTreeSet<String>>)>>,
}

impl RefCache {
    /// The references kept for package `id` if they were made for `version`, else `compute()`'s,
    /// which are kept in their place. `compute` runs without the lock held, so packages are
    /// read in parallel; two that ask for the same package at once both read it, and the later wins.
    pub fn get_or_compute(&self, id: &str, version: &str, compute: impl FnOnce() -> BTreeSet<String>) -> Arc<BTreeSet<String>> {
        if let Some((v, refs)) = self.map.lock().unwrap().get(id) {
            if v == version {
                return refs.clone();
            }
        }
        let refs = Arc::new(compute());
        self.map.lock().unwrap().insert(id.to_string(), (version.to_string(), refs.clone()));
        refs
    }

    /// The references kept for package `id`, if they were made for `version`.
    pub fn get(&self, id: &str, version: &str) -> Option<Arc<BTreeSet<String>>> {
        self.map.lock().unwrap().get(id).filter(|(v, _)| v == version).map(|(_, r)| r.clone())
    }

    /// Forgets the packages that are not in `ids` (uninstalled).
    pub fn retain(&self, ids: &HashSet<String>) {
        self.map.lock().unwrap().retain(|id, _| ids.contains(id));
    }

    #[cfg(test)]
    pub fn len(&self) -> usize {
        self.map.lock().unwrap().len()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::atomic::{AtomicUsize, Ordering};

    fn refs(items: &[&str]) -> BTreeSet<String> {
        items.iter().map(|s| s.to_string()).collect()
    }

    #[test]
    fn reads_a_package_once_for_any_number_of_asks() {
        let cache = RefCache::default();
        let reads = AtomicUsize::new(0);
        for _ in 0..5 {
            let r = cache.get_or_compute("a", "v1", || {
                reads.fetch_add(1, Ordering::SeqCst);
                refs(&["data/x.dsf"])
            });
            assert_eq!(*r, refs(&["data/x.dsf"]));
        }
        assert_eq!(reads.load(Ordering::SeqCst), 1);
    }

    #[test]
    fn reads_again_when_the_package_was_installed_again() {
        let cache = RefCache::default();
        cache.get_or_compute("a", "v1", || refs(&["old"]));
        let r = cache.get_or_compute("a", "v2", || refs(&["new"]));
        assert_eq!(*r, refs(&["new"]));
        // and the new answer is the one kept
        let r = cache.get_or_compute("a", "v2", || panic!("read twice"));
        assert_eq!(*r, refs(&["new"]));
    }

    #[test]
    fn keeps_packages_apart() {
        let cache = RefCache::default();
        cache.get_or_compute("a", "v", || refs(&["from a"]));
        let b = cache.get_or_compute("b", "v", || refs(&["from b"]));
        assert_eq!(*b, refs(&["from b"]));
        assert_eq!(*cache.get_or_compute("a", "v", || panic!()), refs(&["from a"]));
    }

    #[test]
    fn forgets_what_was_uninstalled() {
        let cache = RefCache::default();
        cache.get_or_compute("a", "v", || refs(&["a"]));
        cache.get_or_compute("b", "v", || refs(&["b"]));
        cache.retain(&HashSet::from(["b".to_string()]));
        assert_eq!(cache.len(), 1);
        let reads = AtomicUsize::new(0);
        cache.get_or_compute("a", "v", || {
            reads.fetch_add(1, Ordering::SeqCst);
            refs(&["a"])
        });
        assert_eq!(reads.load(Ordering::SeqCst), 1);
    }

    #[test]
    fn many_threads_asking_at_once_get_one_answer() {
        let cache = Arc::new(RefCache::default());
        let handles: Vec<_> = (0..8)
            .map(|_| {
                let c = cache.clone();
                std::thread::spawn(move || c.get_or_compute("a", "v", || refs(&["x"])).len())
            })
            .collect();
        for h in handles {
            assert_eq!(h.join().unwrap(), 1);
        }
        assert_eq!(cache.len(), 1);
    }
}
