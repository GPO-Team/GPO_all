// Fixed-window counters kept in process memory; the route service runs as a single process.
function createRateLimiter({ limit, windowMs, maxKeys = 10000, now = Date.now }) {
  const entries = new Map();
  const prune = time => {
    for (const [key, entry] of entries) if (entry.resetAt <= time) entries.delete(key);
    for (const key of entries.keys()) {
      if (entries.size < maxKeys) break;
      entries.delete(key);
    }
  };
  const current = (key, time) => {
    const entry = entries.get(key);
    return entry && entry.resetAt > time ? entry : null;
  };
  const retryAfter = (entry, time) => Math.max(1, Math.ceil((entry.resetAt - time) / 1000));
  return {
    // Seconds to wait when the key is already over the limit, otherwise 0.
    blocked(key) {
      const time = now();
      const entry = current(key, time);
      return entry && entry.count >= limit ? retryAfter(entry, time) : 0;
    },
    // Counts one event and returns seconds to wait when it exceeds the limit, otherwise 0.
    hit(key) {
      const time = now();
      let entry = current(key, time);
      if (!entry) {
        if (entries.size >= maxKeys) prune(time);
        entry = { count: 0, resetAt: time + windowMs };
        entries.set(key, entry);
      }
      entry.count += 1;
      return entry.count > limit ? retryAfter(entry, time) : 0;
    },
    reset(key) { entries.delete(key); },
  };
}

module.exports = { createRateLimiter };
