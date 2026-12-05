"""Download and on-disk cache shared by the build-time firmware fetches (the LR1121 image and the bridge's Kite image).

Each fetch names the hash its source publishes (MD5 for the LR1121 sidecars, SHA-256 for a Kite release's SHA256SUMS)
and the exception classes its own module raises, so a caller keeps its own error type.
"""

import hashlib
import urllib.error
import urllib.request


def firmware_cache_path(cache_dir, url, expected_hash=None):
    """The file in `cache_dir` that holds the download of `url` (see cached_http_fetch() for the key)."""
    cache_key = hashlib.sha256(f"{url}|{expected_hash or ''}".encode("utf-8")).hexdigest()
    return cache_dir / cache_key


def cached_http_fetch(cache_dir, *, hash_name, error, not_found):
    """Build a `fetch(url, expected_hash=None) -> bytes` callable backed by an on-disk cache, so repeat and offline
    builds don't re-download the same source.

    The cache key incorporates `expected_hash` (resolved by the caller from the published sidecar or sums file before
    the payload is fetched) rather than being the URL alone. With a moving ref the URL never changes, so a url-only
    key means a corrupt or truncated download poisons the cache permanently: nothing about the request changes on
    retry. Folding the expected hash in means correcting a wrong configured hash (or a fixed upstream sidecar) misses
    the poisoned entry and forces a fresh download. A fetch that has no expected hash to key on (the sidecar itself) is
    cached under the URL alone.

    Data that fails its own hash check is deliberately never written to the cache (verify-before-store): a transient
    network corruption then retries cleanly on the next build.

    @param hash_name hashlib algorithm of `expected_hash` ("md5", "sha256").
    @param error exception class raised for a failed fetch; @param not_found called with the url for an HTTP 404, returns
        the exception to raise (an exception class that takes the url fits).
    """
    cache_dir.mkdir(parents=True, exist_ok=True)

    def fetch(url, expected_hash=None):
        cache_path = firmware_cache_path(cache_dir, url, expected_hash)
        if cache_path.exists():
            return cache_path.read_bytes()
        try:
            with urllib.request.urlopen(url, timeout=30) as response:  # noqa: S310
                data = response.read()
        except urllib.error.HTTPError as err:
            if err.code == 404:
                raise not_found(url) from err
            raise error(f"HTTP {err.code} fetching {url}") from err
        except urllib.error.URLError as err:
            raise error(f"Failed to fetch {url}: {err}") from err
        if expected_hash is None or hashlib.new(hash_name, data).hexdigest() == expected_hash:
            cache_path.write_bytes(data)
        return data

    return fetch
