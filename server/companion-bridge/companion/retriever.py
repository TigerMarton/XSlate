"""Anti-Spoiler Retrieval Engine and Parametric Memory Bleed Guard.

Combines:
  1. Strict position-gated chunk filtering + straddling-chunk truncation;
  2. Dual-mode retrieval:
     - Local recency window (last N chunks right before the cutoff) for
       `recap_chapter`, `recap_story`, and `explain`;
     - First-mention (character introduction) + semantic/BM25 top-K for
       `who_is` and `what_is`;
  3. Dynamic Entity Aliasing (`EntityMasker`): optionally replaces proper nouns
     in retrieved chunks and the user's query with synthetic placeholders
     (`[ENTITY_1]`, `[ENTITY_2]`, ...) before sending to the LLM, then restores
     the real names in the answer—mathematically preventing the LLM from
     recognizing famous characters (e.g., Paul Atreides, Gollum, Kaladin) and
     leaking pre-trained spoilers!
"""

from __future__ import annotations

from dataclasses import dataclass, field
import math
import re
import threading
from typing import Callable

from companion.alignment import CutoffResolution, filter_and_truncate_chunks
from companion.epub_indexer import ParsedBook, TextChunk

EmbedFn = Callable[[list[str]], list[list[float]]]


@dataclass
class RetrievalResult:
    cutoff: CutoffResolution
    selected_chunks: list[TextChunk]
    first_mention_chunk: TextChunk | None
    earlier_chunks: list[TextChunk] = field(default_factory=list)


def _tokenize_bm25(text: str) -> list[str]:
    return re.findall(r"[a-z0-9']+", text.lower())


def _cosine_sim(a: list[float], b: list[float]) -> float:
    if not a or not b or len(a) != len(b):
        return 0.0
    dot = sum(x * y for x, y in zip(a, b))
    na = math.sqrt(sum(x * x for x in a))
    nb = math.sqrt(sum(y * y for y in b))
    if na == 0.0 or nb == 0.0:
        return 0.0
    return dot / (na * nb)


def _sample_evenly(chunks: list[TextChunk], limit: int) -> list[TextChunk]:
    """Select up to `limit` chunks evenly across `chunks` while preserving order."""
    if limit <= 0 or not chunks:
        return []
    if len(chunks) <= limit:
        return list(chunks)
    if limit == 1:
        return [chunks[0]]
    indices: list[int] = []
    seen: set[int] = set()
    for i in range(limit):
        idx = round(i * (len(chunks) - 1) / (limit - 1))
        if idx not in seen:
            seen.add(idx)
            indices.append(idx)
    return [chunks[i] for i in indices]


STOP_ENTITY_WORDS = frozenset(
    {
        "The", "And", "But", "For", "Nor", "Or", "Yet", "So", "In", "On", "At", "To", "From", "By", "With", "As",
        "Into", "Like", "Through", "After", "Over", "Between", "Out", "Against", "During", "Without", "Before",
        "Under", "Around", "Among", "He", "She", "They", "We", "You", "It", "His", "Her", "Their", "Our", "Your",
        "Its", "Who", "What", "Where", "When", "Why", "How", "This", "That", "These", "Those", "There", "Here",
        "Then", "Now", "Chapter", "Part", "Book", "Prologue", "Epilogue", "One", "Two", "Three", "Four", "Five",
        "Once", "Perhaps", "However", "Well", "Wait", "Meanwhile", "Suddenly", "Yes", "No", "Still", "Even",
        "Just", "Only", "Could", "Would", "Should", "May", "Might", "Must", "Can", "Will", "Did", "Does", "Was",
        "Were", "Had", "Have", "Has", "Are", "Being", "Been", "Always", "Never", "Everyone", "Someone", "Anyone",
        "Nothing", "Everything", "Something", "First", "Last", "Next", "Some", "Many", "Most", "Both", "Each",
        "Every", "Any", "All", "Another", "Other", "More", "Much", "Such", "Very", "Rather", "Quite", "Instead",
        "Though", "Although", "Because", "Since", "While", "Until", "Unless", "Except", "Besides", "Finally",
        "Later", "Soon", "Almost", "Already", "Again", "Still", "Maybe", "Actually",
    }
)

HONORIFIC_WORDS = frozenset(
    {
        "mr", "mrs", "ms", "miss", "dr", "prof", "professor", "sir", "lord", "lady", "master", "mistress",
        "captain", "capt", "commander", "major", "colonel", "general", "sergeant", "lieutenant", "king",
        "queen", "prince", "princess", "elder", "father", "mother", "brother", "sister", "saint",
    }
)


def _strip_possessive(word: str) -> str:
    return re.sub(r"(?:'s|’s|s'|s’)$", lambda m: "s" if m.group(0).startswith("s") else "", word)


def _entity_search_patterns(target: str) -> list[re.Pattern[str]]:
    clean = _strip_possessive(" ".join(target.split()).strip())
    if not clean:
        return []
    patterns = [re.compile(r"\b" + re.escape(clean) + r"(?:'s|’s)?\b", flags=re.IGNORECASE)]
    tokens = [
        t for t in re.findall(r"[A-Za-z][A-Za-z'-]{1,}", clean)
        if t.lower() not in HONORIFIC_WORDS and t.capitalize() not in STOP_ENTITY_WORDS and len(t) >= 3
    ]
    if len(tokens) > 1 or any(w.lower() in HONORIFIC_WORDS for w in clean.split()):
        for tok in sorted(tokens, key=len, reverse=True):
            patterns.append(re.compile(r"\b" + re.escape(tok) + r"(?:'s|’s)?\b", flags=re.IGNORECASE))
    return patterns


def extract_top_entities(texts: list[str], limit: int = 8) -> list[str]:
    """Extract likely recurring proper nouns (preferring mid-sentence capitals)."""
    mid_counts: dict[str, int] = {}
    any_counts: dict[str, int] = {}
    for text in texts:
        for m in re.finditer(r"\b([A-Z][a-z]{2,}(?:\s+[A-Z][a-z]{2,})?)\b", text):
            cand = m.group(1)
            parts = cand.split()
            if parts[0] in STOP_ENTITY_WORDS:
                if len(parts) == 1:
                    continue
                cand = " ".join(parts[1:])
            if cand in STOP_ENTITY_WORDS or len(cand) < 3:
                continue
            any_counts[cand] = any_counts.get(cand, 0) + 1
            prefix = text[max(0, m.start() - 3) : m.start()]
            # Treat as mid-sentence if preceded by lowercase/comma/quote-without-period
            is_mid = bool(re.search(r"[a-z,;:\-]\s+$", prefix))
            if is_mid or " " in cand:
                mid_counts[cand] = mid_counts.get(cand, 0) + 1

    ranked = sorted(
        any_counts.keys(),
        key=lambda c: (mid_counts.get(c, 0) > 0, mid_counts.get(c, 0), any_counts[c], len(c)),
        reverse=True,
    )
    out: list[str] = []
    for cand in ranked:
        if len(out) >= limit:
            break
        if mid_counts.get(cand, 0) >= 1 or any_counts.get(cand, 0) >= 2:
            out.append(cand)
    return out


def merge_adjacent_chunks(chunks: list[TextChunk]) -> list[TextChunk]:
    """Stitch contiguous same-spine chunks, stripping 40-word indexer overlap."""
    if not chunks:
        return []
    ordered = sorted(chunks, key=lambda c: (c.spine_index, c.chunk_index, c.char_start))
    merged: list[TextChunk] = [ordered[0]]
    for nxt in ordered[1:]:
        cur = merged[-1]
        if nxt.spine_index == cur.spine_index and nxt.char_start <= cur.char_end + 4:
            cur_words = cur.text.split()
            nxt_words = nxt.text.split()
            overlap_k = 0
            max_k = min(len(cur_words), len(nxt_words), 60)
            for k in range(max_k, 2, -1):
                if cur_words[-k:] == nxt_words[:k]:
                    overlap_k = k
                    break
            if overlap_k > 0:
                tail_text = " ".join(nxt_words[overlap_k:]).strip()
                combined_text = (cur.text.rstrip() + " " + tail_text).strip() if tail_text else cur.text
                merged[-1] = TextChunk(
                    canonical_book_id=cur.canonical_book_id,
                    spine_index=cur.spine_index,
                    spine_href=cur.spine_href,
                    chapter_title=cur.chapter_title,
                    chunk_index=cur.chunk_index,
                    char_start=cur.char_start,
                    char_end=max(cur.char_end, nxt.char_end),
                    chapter_total_chars=cur.chapter_total_chars,
                    global_char_start=cur.global_char_start,
                    global_char_end=max(cur.global_char_end, nxt.global_char_end),
                    book_total_chars=cur.book_total_chars,
                    text=combined_text,
                )
                continue
        merged.append(nxt)
    return merged


def _pack_chunks_to_budget(chunks: list[TextChunk], max_chars: int) -> list[TextChunk]:
    if max_chars <= 0 or not chunks:
        return list(chunks)
    out: list[TextChunk] = []
    used = 0
    for c in chunks:
        c_len = len(c.text) + len(c.chapter_title) + 24
        if out and used + c_len > max_chars:
            break
        out.append(c)
        used += c_len
    return out


def _pick_unique(
    candidates: list[TextChunk],
    chosen: list[TextChunk],
    seen: set[tuple[int, int]],
    cap: int,
) -> None:
    """Append chunks from `candidates` into `chosen` until `len(chosen) >= cap`."""
    for c in candidates:
        if len(chosen) >= cap:
            break
        key = (c.spine_index, c.chunk_index)
        if key not in seen:
            seen.add(key)
            chosen.append(c)


class SpoilerFreeRetriever:
    """Retrieves spoiler-gated chunks using hybrid lexical (BM25) + dense vector similarity."""

    def __init__(self, embed_fn: EmbedFn | None = None) -> None:
        self.embed_fn = embed_fn
        self._chunk_vectors: dict[tuple[str, int, int], list[float]] = {}
        self._vectored: set[str] = set()
        self._vec_lock = threading.Lock()

    def index_book_vectors(self, book: ParsedBook) -> None:
        if self.embed_fn is None or not book.chunks:
            return
        texts = [c.text for c in book.chunks]
        batch_size = 32
        local: dict[tuple[str, int, int], list[float]] = {}
        for i in range(0, len(texts), batch_size):
            batch = texts[i : i + batch_size]
            vecs = self.embed_fn(batch)
            for chunk, vec in zip(book.chunks[i : i + batch_size], vecs):
                local[(book.canonical_book_id, chunk.spine_index, chunk.chunk_index)] = vec
        # Publish only once the whole book is embedded so ranking never mixes
        # a half-vectored book.
        with self._vec_lock:
            self._chunk_vectors.update(local)
            self._vectored.add(book.canonical_book_id)

    def has_vectors(self, book_id: str) -> bool:
        with self._vec_lock:
            return book_id in self._vectored

    def drop_book_vectors(self, book_id: str) -> None:
        with self._vec_lock:
            self._vectored.discard(book_id)
            for k in [k for k in self._chunk_vectors if k[0] == book_id]:
                del self._chunk_vectors[k]

    @staticmethod
    def _current_chapter_chunks(eligible: list[TextChunk], cutoff: CutoffResolution) -> list[TextChunk]:
        if not eligible:
            return []
        target_spine = cutoff.cutoff_spine_index
        norm_title = " ".join((cutoff.matched_chapter_title or "").lower().split())
        if norm_title:
            in_ch = [
                c
                for c in eligible
                if c.spine_index == target_spine
                or (c.spine_index < target_spine and " ".join(c.chapter_title.lower().split()) == norm_title)
            ]
            # Keep only contiguous chapter run ending at target_spine
            if in_ch:
                spines = sorted({c.spine_index for c in in_ch})
                contig_start = target_spine
                while (contig_start - 1) in spines:
                    contig_start -= 1
                return [c for c in in_ch if c.spine_index >= contig_start]
        in_ch = [c for c in eligible if c.spine_index == target_spine]
        return in_ch if in_ch else list(eligible[-4:])

    def retrieve(
        self,
        book: ParsedBook,
        cutoff: CutoffResolution,
        action_type: str,
        selected_text: str = "",
        anchor_text: str = "",
        question: str = "",
        top_k: int = 8,
        max_context_chars: int = 10500,
    ) -> RetrievalResult:
        eligible = filter_and_truncate_chunks(book, cutoff)
        if not eligible:
            return RetrievalResult(cutoff=cutoff, selected_chunks=[], first_mention_chunk=None)

        action = (action_type or "who_is").strip().lower()

        # Recap current chapter: full/merged current chapter so far (~80% budget)
        # plus 1-2 immediate earlier-story anchors (~20% budget) for continuity.
        if action == "recap_chapter":
            ch_chunks = self._current_chapter_chunks(eligible, cutoff)
            first_ch_spine = ch_chunks[0].spine_index if ch_chunks else cutoff.cutoff_spine_index
            earlier_pool = [c for c in eligible if c.spine_index < first_ch_spine]

            ch_budget = int(max_context_chars * 0.80)
            earlier_budget = max_context_chars - ch_budget

            merged_ch = merge_adjacent_chunks(ch_chunks)
            if sum(len(c.text) for c in merged_ch) <= ch_budget:
                chosen_ch = merged_ch
            else:
                cap = max(top_k, 10)
                tail = ch_chunks[-3:]
                head_pool = ch_chunks[:-3]
                sampled = ([head_pool[0]] if head_pool else []) + _sample_evenly(head_pool[1:], max(0, cap - len(tail) - 1)) + tail
                chosen_ch = _pack_chunks_to_budget(merge_adjacent_chunks(sampled), ch_budget)

            chosen_earlier: list[TextChunk] = []
            if earlier_pool and earlier_budget > 400:
                entities = extract_top_entities([c.text for c in chosen_ch], limit=6)
                seen_e: set[tuple[int, int]] = set()
                _pick_unique([earlier_pool[-1]], chosen_earlier, seen_e, 1)
                if entities:
                    ranked_earlier = self._rank_chunks(book.canonical_book_id, earlier_pool[:-1], " ".join(entities))
                    _pick_unique(ranked_earlier, chosen_earlier, seen_e, 2)
                chosen_earlier = _pack_chunks_to_budget(merge_adjacent_chunks(chosen_earlier), earlier_budget)

            return RetrievalResult(
                cutoff=cutoff,
                selected_chunks=chosen_ch,
                first_mention_chunk=None,
                earlier_chunks=chosen_earlier,
            )

        # Follow-up: connect the current chapter back to the wider story (~70% earlier story, ~30% current chapter).
        if action == "chapter_story_fit":
            ch_chunks = self._current_chapter_chunks(eligible, cutoff)
            first_ch_spine = ch_chunks[0].spine_index if ch_chunks else cutoff.cutoff_spine_index
            earlier_pool = [c for c in eligible if c.spine_index < first_ch_spine]

            earlier_budget = int(max_context_chars * 0.70)
            ch_budget = max_context_chars - earlier_budget

            ch_anchor: list[TextChunk] = []
            seen_ch: set[tuple[int, int]] = set()
            if ch_chunks:
                _pick_unique([ch_chunks[0]], ch_anchor, seen_ch, 1)
                _pick_unique(ch_chunks[-2:], ch_anchor, seen_ch, 3)
            chosen_ch = _pack_chunks_to_budget(merge_adjacent_chunks(ch_anchor), ch_budget)

            chosen_earlier: list[TextChunk] = []
            if earlier_pool:
                entities = extract_top_entities([c.text for c in ch_chunks], limit=8)
                seen_e: set[tuple[int, int]] = set()
                _pick_unique([earlier_pool[-1]], chosen_earlier, seen_e, 1)
                if entities:
                    ranked_earlier = self._rank_chunks(book.canonical_book_id, earlier_pool, " ".join(entities))
                    _pick_unique(ranked_earlier, chosen_earlier, seen_e, 5)
                # Fill remaining earlier slots with spine milestones so broad arcs are represented
                by_spine: dict[int, list[TextChunk]] = {}
                for c in earlier_pool:
                    by_spine.setdefault(c.spine_index, []).append(c)
                milestones = [grp[len(grp) // 2] for _sp, grp in sorted(by_spine.items())]
                _pick_unique(_sample_evenly(milestones, 4), chosen_earlier, seen_e, 8)
                chosen_earlier.sort(key=lambda c: (c.spine_index, c.chunk_index))
                chosen_earlier = _pack_chunks_to_budget(merge_adjacent_chunks(chosen_earlier), earlier_budget)

            return RetrievalResult(
                cutoff=cutoff,
                selected_chunks=chosen_ch,
                first_mention_chunk=None,
                earlier_chunks=chosen_earlier,
            )

        # Recap story so far: sample representative chunks per chapter + recent progression, overlap-merged.
        if action == "recap_story":
            cap = max(top_k, 14)
            if len(eligible) <= cap:
                chosen = list(eligible)
            else:
                tail = eligible[-3:]
                earlier = eligible[:-3]
                by_spine: dict[int, list[TextChunk]] = {}
                for c in earlier:
                    by_spine.setdefault(c.spine_index, []).append(c)
                spine_reps = [grp[len(grp) // 2] for _sp, grp in sorted(by_spine.items())]
                sampled_earlier = _sample_evenly(spine_reps, cap - len(tail))
                if len(sampled_earlier) < cap - len(tail):
                    sampled_earlier = _sample_evenly(earlier, cap - len(tail))
                chosen = sampled_earlier + tail
            merged = _pack_chunks_to_budget(merge_adjacent_chunks(chosen), max_context_chars)
            return RetrievalResult(cutoff=cutoff, selected_chunks=merged, first_mention_chunk=None)

        # Custom follow-up question: retrieve across all eligible chunks up to cutoff.
        if action == "follow_up":
            q = (question or selected_text or anchor_text).strip()
            cap = max(top_k, 8)
            entities = extract_top_entities([q], limit=4)
            rank_query = f"{q} {' '.join(entities)}".strip()
            ranked = self._rank_chunks(book.canonical_book_id, eligible, rank_query)
            chosen_f: list[TextChunk] = []
            seen_f: set[tuple[int, int]] = set()
            _pick_unique([eligible[-1]], chosen_f, seen_f, cap)
            _pick_unique(ranked, chosen_f, seen_f, cap)
            merged = _pack_chunks_to_budget(merge_adjacent_chunks(chosen_f), max_context_chars)
            return RetrievalResult(cutoff=cutoff, selected_chunks=merged, first_mention_chunk=None)

        if action == "explain":
            cap = max(top_k, 8)
            target = (selected_text or anchor_text).strip()
            local_tail = eligible[-3:]
            remaining = eligible[:-3]
            entities = extract_top_entities([target], limit=4)
            rank_query = f"{target} {' '.join(entities)}".strip()
            ranked = self._rank_chunks(book.canonical_book_id, remaining, rank_query)
            chosen_ex: list[TextChunk] = []
            seen_ex: set[tuple[int, int]] = set()
            _pick_unique(local_tail, chosen_ex, seen_ex, cap)
            _pick_unique(ranked, chosen_ex, seen_ex, cap)
            merged = _pack_chunks_to_budget(merge_adjacent_chunks(chosen_ex), max_context_chars)
            return RetrievalResult(cutoff=cutoff, selected_chunks=merged, first_mention_chunk=None)

        # Entity / concept lookup (`who_is`, `what_is`):
        # Rank strictly by the target entity/variants (never diluted by unrelated bottom-of-page prose),
        # while still preserving the immediate current-page chunk explicitly.
        cap = max(top_k, 8)
        first_mention: TextChunk | None = None
        recent_mentions: list[TextChunk] = []
        target = selected_text.strip()
        if target:
            matching: list[TextChunk] = []
            seen_m: set[tuple[int, int]] = set()
            for pat in _entity_search_patterns(target):
                for c in eligible:
                    key = (c.spine_index, c.chunk_index)
                    if key not in seen_m and pat.search(c.text):
                        seen_m.add(key)
                        matching.append(c)
                if len(matching) >= 3:
                    break
            if matching:
                matching.sort(key=lambda c: (c.spine_index, c.chunk_index))
                first_mention = matching[0]
                recent_mentions = list(reversed(matching[-3:]))

        stripped_tokens = [
            t for t in re.findall(r"[A-Za-z][A-Za-z'-]{1,}", _strip_possessive(target))
            if t.lower() not in HONORIFIC_WORDS and len(t) >= 3
        ]
        query_str = " ".join(stripped_tokens) if stripped_tokens else (target or anchor_text)
        ranked = self._rank_chunks(book.canonical_book_id, eligible, query_str, focus_term=" ".join(stripped_tokens) or target)

        chosen_list: list[TextChunk] = []
        seen_keys: set[tuple[int, int]] = set()

        if first_mention is not None:
            _pick_unique([first_mention], chosen_list, seen_keys, cap)
        _pick_unique([eligible[-1]], chosen_list, seen_keys, cap)
        _pick_unique(recent_mentions, chosen_list, seen_keys, min(cap, len(chosen_list) + 2))
        _pick_unique(ranked, chosen_list, seen_keys, cap)

        merged = _pack_chunks_to_budget(merge_adjacent_chunks(chosen_list), max_context_chars)
        return RetrievalResult(cutoff=cutoff, selected_chunks=merged, first_mention_chunk=first_mention)

    def _rank_chunks(
        self,
        book_id: str,
        chunks: list[TextChunk],
        query: str,
        focus_term: str = "",
    ) -> list[TextChunk]:
        if not chunks:
            return []
        q_tokens = _tokenize_bm25(query)
        focus_tokens = _tokenize_bm25(focus_term) if focus_term else []

        # Compute IDF across eligible chunks
        n_docs = len(chunks)
        doc_Tokens = [_tokenize_bm25(c.text) for c in chunks]
        avg_dl = sum(len(t) for t in doc_Tokens) / max(1, n_docs)
        df: dict[str, int] = {}
        for toks in doc_Tokens:
            for w in set(toks):
                df[w] = df.get(w, 0) + 1

        q_vec: list[float] | None = None
        if self.embed_fn is not None and query:
            try:
                q_vec = self.embed_fn([query])[0]
            except Exception:
                q_vec = None

        scored: list[tuple[float, TextChunk]] = []
        k1 = 1.5
        b = 0.75
        for idx, (chunk, toks) in enumerate(zip(chunks, doc_Tokens)):
            tf_map: dict[str, int] = {}
            for w in toks:
                tf_map[w] = tf_map.get(w, 0) + 1
            dl = max(1, len(toks))

            bm25 = 0.0
            for qt in q_tokens:
                f = tf_map.get(qt, 0)
                if f == 0:
                    continue
                n_q = df.get(qt, 0)
                idf = math.log(1.0 + (n_docs - n_q + 0.5) / (n_q + 0.5))
                bm25 += idf * (f * (k1 + 1.0)) / (f + k1 * (1.0 - b + b * dl / avg_dl))

            # Boost exact focus_term matches
            if focus_tokens:
                focus_hits = sum(1 for ft in focus_tokens if tf_map.get(ft, 0) > 0)
                if focus_hits == len(focus_tokens):
                    bm25 += 4.0

            vec_score = 0.0
            if q_vec is not None:
                with self._vec_lock:
                    c_vec = self._chunk_vectors.get((book_id, chunk.spine_index, chunk.chunk_index))
                if c_vec is not None:
                    vec_score = _cosine_sim(q_vec, c_vec) * 5.0

            # Slight recency tie-breaker (more recent eligible chunks score marginally higher)
            recency = 0.25 * (idx / max(1, n_docs))
            scored.append((bm25 + vec_score + recency, chunk))

        scored.sort(key=lambda pair: pair[0], reverse=True)
        return [c for _s, c in scored]


class EntityMasker:
    """Masks proper nouns in retrieved chunks & query to prevent LLM parametric memory bleed."""

    STOP_CAPITALS = STOP_ENTITY_WORDS

    def __init__(self, focus_entity: str = "", extra_entities: list[str] | None = None) -> None:
        self.forward_map: dict[str, str] = {}
        self.reverse_map: dict[str, str] = {}
        self._counter = 0

        if focus_entity and len(focus_entity.strip()) >= 2:
            self._register(focus_entity.strip())
        for ent in extra_entities or []:
            if ent and len(ent.strip()) >= 2:
                self._register(ent.strip())

    def _register(self, name: str) -> str:
        clean = " ".join(name.split())
        low = clean.lower()
        for existing, token in self.forward_map.items():
            if existing.lower() == low:
                return token
        self._counter += 1
        token = f"ENTITY_{self._counter}"
        self.forward_map[clean] = token
        self.reverse_map[token] = clean
        # If multi-word name (e.g., "Paul Atreides"), also register individual capitalized parts
        parts = [p for p in re.findall(r"[A-Z][a-z]{2,}", clean) if p not in self.STOP_CAPITALS]
        if len(parts) > 1:
            for p in parts:
                if p.lower() not in {k.lower() for k in self.forward_map}:
                    self._counter += 1
                    ptok = f"ENTITY_{self._counter}"
                    self.forward_map[p] = ptok
                    self.reverse_map[ptok] = p
        return token

    def learn_from_texts(self, texts: list[str], max_entities: int = 16) -> None:
        """Auto-detect recurring mid-sentence proper nouns in the retrieved excerpts."""
        for cand in extract_top_entities(texts, limit=max_entities):
            if len(self.forward_map) >= max_entities:
                break
            self._register(cand)

    def mask_text(self, text: str) -> str:
        if not text or not self.forward_map:
            return text
        out = text
        # Replace longest names first so "Paul Atreides" is replaced before "Paul"
        for name in sorted(self.forward_map.keys(), key=len, reverse=True):
            token = self.forward_map[name]
            out = re.sub(r"\b" + re.escape(name) + r"\b", token, out, flags=re.IGNORECASE)
        return out

    def unmask_text(self, text: str) -> str:
        if not text or not self.reverse_map:
            return text
        out = text
        for token in sorted(self.reverse_map.keys(), key=len, reverse=True):
            real_name = self.reverse_map[token]
            out = re.sub(r"\[?\b" + re.escape(token) + r"\b\]?", real_name, out, flags=re.IGNORECASE)
        return out
