"""LocalAI / OpenAI-compatible LLM Client with Dynamic Model Discovery.

Features:
  * Dynamic Active-Model Auto-Discovery (`LOCALAI_CHAT_MODEL=auto`): queries
    `/v1/models` on LocalAI and picks the first available model from
    `LOCALAI_MODEL_PREFERENCE` (e.g. `qwen3-14b,qwen2.5-9b-instruct,qwen3-8b`),
    or falls back to the first loaded chat model—allowing the user to swap
    between `qwen3-14b` and `9b` without restarting or reconfiguring!
  * Automatic `qwen3` `<think>` suppression (`chat_template_kwargs: {"enable_thinking": false}`
    + `/no_think` + regex stripping of `<think>...</think>` blocks).
  * Anti-Spoiler Prompt Framing + Optional Dynamic Entity Masking to eliminate
    parametric memory bleed on famous books.
  * Tight e-ink output formatter (strips `<think>`, markdown, filler preambles,
    and truncates cleanly on sentence boundaries) plus compact follow-up questions.
"""

from __future__ import annotations

import json
import re
import urllib.error
import urllib.request

from companion.epub_indexer import TextChunk
from companion.retriever import EntityMasker

MAX_ANSWER_CHARS = 1400
MAX_FOLLOWUPS = 3
MAX_FOLLOWUP_LABEL_CHARS = 54

ACTION_BUDGETS: dict[str, tuple[int, int]] = {
    "who_is": (600, 220),
    "what_is": (600, 220),
    "explain": (650, 240),
    "recap_chapter": (900, 300),
    "chapter_story_fit": (950, 320),
    "recap_story": (950, 320),
    "follow_up": (750, 260),
}

SYSTEM_PROMPT = """You are a spoiler-free book reference assistant embedded in an e-reader.
RULES:
1. STRICT CUTOFF: Use ONLY facts explicitly established in the provided excerpts (which stop at the current page). Never pull in outside knowledge or hint at future plot points.
2. DIRECT VOICE: Write crisp, active plain prose (NO markdown, NO asterisks, NO bullets in the main answer). Never address or mention "the reader". Never use filler or hedging like "For the reader", "It seems", "It appears", "Based on the excerpts", or "up to this point".
3. RIGHT-SIZED LENGTH: Match length to evidence. State sparse facts in 1-2 direct sentences without padding.
4. IF NOT REVEALED: If the excerpts do not establish the answer, reply only: "Not yet revealed up to this point in the book."
"""


def _strip_filler_preamble(text: str) -> str:
    """Remove repetitive conversational throat-clearing from the start of an answer."""
    if not text:
        return ""
    patterns = (
        r"^(?:For the reader,?\s*)+",
        r"^(?:Based on (?:the )?(?:provided |given )?excerpts?,?\s*)+",
        r"^(?:According to (?:the )?(?:provided )?(?:text|excerpts?),?\s*)+",
        r"^(?:From (?:what (?:is|has been) )?(?:revealed|established|shown)(?: so far)?,?\s*)+",
        r"^(?:Up to this point(?: in (?:the )?(?:book|story|chapter))?,?\s*)+",
        r"^(?:It (?:seems|appears)(?: like| that)?\s+)+",
    )
    out = text.strip()
    changed = True
    while changed and out:
        changed = False
        for pat in patterns:
            updated = re.sub(pat, "", out, flags=re.IGNORECASE).strip()
            if updated != out and updated:
                out = updated[0].upper() + updated[1:]
                changed = True
    return out


def _clean_followup_question(question: str) -> str:
    clean = " ".join(re.sub(r"[*_`#]+", "", question).split()).strip()
    clean = re.sub(r"^(?:[-*•\d.)]+\s*)+", "", clean).strip()
    # Strip outer paired quotation marks while preserving internal apostrophes (e.g. possessives).
    while len(clean) >= 2 and ((clean[0] == '"' and clean[-1] == '"') or (clean[0] == "'" and clean[-1] == "'")):
        clean = clean[1:-1].strip()
    return clean


def _shorten_followup_label(question: str, max_chars: int = MAX_FOLLOWUP_LABEL_CHARS) -> str:
    clean = _clean_followup_question(question)
    if not clean:
        return ""
    lead_patterns = (
        r"^(?:can you |could you |please )?(?:explain|tell me about|tell me|clarify|describe)\s+",
        r"^what do we know about\s+",
    )
    for pat in lead_patterns:
        trimmed = re.sub(pat, "", clean, flags=re.IGNORECASE).strip()
        if trimmed and trimmed != clean:
            clean = trimmed[0].upper() + trimmed[1:]
    if len(clean) <= max_chars:
        return clean

    # Trim trailing filler phrases cleanly while preserving the question mark.
    has_q = clean.endswith("?")
    core = clean[:-1].rstrip() if has_q else clean
    tail_patterns = (
        r"\s+(?:up to this point|at this point|so far|right now)(?:\s+in (?:the )?(?:book|story|chapter))?$",
        r"\s+in (?:this|the) (?:chapter|story|book|excerpts?)$",
    )
    for pat in tail_patterns:
        shortened = re.sub(pat, "", core, flags=re.IGNORECASE).rstrip(" ,;:-")
        candidate = (shortened + "?") if has_q else shortened
        if len(candidate) >= 12:
            clean = candidate
            core = shortened
            if len(clean) <= max_chars:
                return clean

    # Check if an earlier clause before comma/semicolon stands cleanly on its own.
    for sep in (", ", "; ", " — "):
        idx = clean.find(sep)
        if 14 <= idx <= max_chars:
            clause = clean[:idx].rstrip(" ,;:-")
            last_word = clause.split()[-1].lower().strip("?'\"")
            if last_word not in {"a", "an", "the", "to", "of", "in", "on", "at", "for", "with", "by", "from", "and", "or"}:
                return (clause + "?") if (has_q and not clause.endswith("?")) else clause

    # Last resort: ellipsize cleanly without fabricating a fake question mark on a broken fragment.
    limit = max(12, max_chars - 3)
    cut = clean[:limit]
    last_space = cut.rfind(" ")
    if last_space >= limit // 2:
        cut = cut[:last_space]
    dangling = {"a", "an", "the", "to", "of", "in", "on", "at", "for", "with", "by", "from", "and", "or", "his", "her", "their", "its", "my", "our", "your"}
    words = cut.rstrip(" ,;:-?").split()
    while len(words) > 2 and words[-1].lower() in dangling:
        words.pop()
    return (" ".join(words) if words else cut.rstrip(" ,;:-?")) + "..."


def parse_answer_and_followups(
    raw_reply: str,
    action_type: str,
    selected_text: str = "",
    masker: EntityMasker | None = None,
    max_chars: int = MAX_ANSWER_CHARS,
) -> tuple[str, list[dict[str, str]]]:
    """Split `<think>`-free reply into cleaned answer prose + compact follow-up options."""
    if not raw_reply:
        return "", []

    # Remove <think> before splitting so hidden reasoning never leaks into FOLLOW_UPS
    stripped = re.sub(r"<think>.*?</think>", " ", raw_reply, flags=re.DOTALL | re.IGNORECASE)
    if "<think>" in stripped.lower():
        stripped = re.sub(r"<think>.*$", " ", stripped, flags=re.DOTALL | re.IGNORECASE)

    m_fu = re.search(
        r"(?:^|\n)\s*(?:[*_`#]+\s*)*(?:SUGGESTED\s+)?FOLLOW[_\s-]*UPS?(?:\s+QUESTIONS?)?(?:\s*[*_`#]+)?\s*:?(?:\s*\n|\s+(?=[-*•\d]))",
        stripped,
        flags=re.IGNORECASE,
    )
    if m_fu:
        answer_raw = stripped[: m_fu.start()].strip()
        fu_block = stripped[m_fu.end() :].strip()
    else:
        answer_raw = stripped.strip()
        fu_block = ""

    if masker:
        answer_raw = masker.unmask_text(answer_raw)
        fu_block = masker.unmask_text(fu_block)

    answer_clean = _strip_filler_preamble(strip_thinking_and_markdown(answer_raw))
    answer_final = enforce_eink_length(answer_clean, max_chars=max_chars)

    follow_ups: list[dict[str, str]] = []
    seen_labels: set[str] = set()

    def _add_fu(label: str, f_action: str, query: str) -> None:
        if len(follow_ups) >= MAX_FOLLOWUPS:
            return
        short_lbl = _shorten_followup_label(label)
        if len(short_lbl) < 6:
            return
        norm = short_lbl.lower().rstrip("?.!")
        if norm in seen_labels:
            return
        seen_labels.add(norm)
        follow_ups.append({"label": short_lbl, "action_type": f_action, "query": " ".join(query.split())[:110]})

    action = (action_type or "who_is").strip().lower()
    if answer_final and "not yet revealed" not in answer_final.lower():
        if action == "recap_chapter":
            _add_fu("How this fits the story", "chapter_story_fit", "")
        if fu_block:
            for line in fu_block.splitlines():
                line_clean = _clean_followup_question(line)
                if not line_clean or len(line_clean) < 8:
                    continue
                _add_fu(line_clean, "follow_up", line_clean)
        if action in ("who_is", "what_is") and selected_text.strip() and len(follow_ups) < 2:
            _add_fu("Recent scenes & ties", "follow_up", f"Recent scenes and relationships involving {selected_text.strip()}")

    return answer_final, follow_ups


def is_reasoning_model(model_name: str) -> bool:
    low = (model_name or "").lower()
    return "qwen3" in low or "deepseek-r1" in low or "qwq" in low or "reasoning" in low


def strip_thinking_and_markdown(raw_text: str) -> str:
    """Remove `<think>...</think>` blocks and Markdown formatting while preserving paragraph breaks."""
    if not raw_text:
        return ""
    # Strip complete <think>...</think> blocks
    s = re.sub(r"<think>.*?</think>", " ", raw_text, flags=re.DOTALL | re.IGNORECASE)
    # If an unclosed <think> tag consumed the start of the output, remove it
    if "<think>" in s.lower():
        s = re.sub(r"<think>.*$", " ", s, flags=re.DOTALL | re.IGNORECASE)
    # Strip markdown bold/italics/code/headers
    s = re.sub(r"[*_`#]+", "", s)
    s = re.sub(r"^\s*[-•]\s+", "", s, flags=re.MULTILINE)
    # Normalize whitespace within each paragraph while preserving intentional paragraph breaks.
    s = s.replace("\r\n", "\n").replace("\r", "\n")
    paragraphs = [" ".join(part.split()) for part in re.split(r"\n\s*\n", s)]
    return "\n\n".join(p for p in paragraphs if p).strip()


def enforce_eink_length(text: str, max_chars: int = MAX_ANSWER_CHARS) -> str:
    """Ensure the response fits comfortably inside the e-reader's static bounding box."""
    clean = strip_thinking_and_markdown(text)
    if len(clean) <= max_chars:
        return clean
    window = clean[:max_chars]
    # Try to cut at the last sentence-ending punctuation mark (. ! ?)
    last_sent = -1
    for m in re.finditer(r'[.!?](?:["\'])?(?:\s|$)', window):
        if m.end() >= max_chars // 3:
            last_sent = m.end()
    if last_sent != -1:
        return window[:last_sent].strip()
    # Fall back to last word boundary + ellipsis
    last_space = window.rfind(" ", 0, max_chars - 3)
    if last_space > max_chars // 2:
        return window[:last_space].rstrip(" ,;:-") + "..."
    return window[: max_chars - 3] + "..."


def build_user_prompt(
    action_type: str,
    excerpts: list[TextChunk],
    selected_text: str = "",
    anchor_text: str = "",
    question: str = "",
    earlier_excerpts: list[TextChunk] | None = None,
    masker: EntityMasker | None = None,
    disable_think_suffix: bool = False,
    book_title: str = "",
    book_author: str = "",
    progress_label: str = "",
    include_followups: bool = True,
) -> str:
    del book_title, book_author, progress_label  # Intentionally omitted to prevent third-person filler & bleed

    blocks: list[str] = []
    idx = 1
    for c in earlier_excerpts or []:
        txt = masker.mask_text(c.text) if masker else c.text
        blocks.append(f"[EARLIER STORY {idx} - {c.chapter_title}]\n{txt}")
        idx += 1
    for c in excerpts:
        txt = masker.mask_text(c.text) if masker else c.text
        prefix = "CURRENT CHAPTER" if action_type in ("recap_chapter", "chapter_story_fit") else "EXCERPT"
        blocks.append(f"[{prefix} {idx} - {c.chapter_title}]\n{txt}")
        idx += 1
    context_str = "\n\n".join(blocks) if blocks else "[NO EXCERPTS FOUND BEFORE CURRENT PAGE]"

    sel = masker.mask_text(selected_text) if (masker and selected_text) else selected_text
    anc = masker.mask_text(anchor_text) if (masker and anchor_text) else anchor_text
    q_masked = masker.mask_text(question) if (masker and question) else question

    action = (action_type or "who_is").strip().lower()
    if action == "who_is":
        task = (
            f"Identify '{sel}' directly in 2-4 crisp sentences: role, introduction, and current situation "
            "established in the excerpts."
        )
    elif action == "what_is":
        task = (
            f"Define '{sel}' directly in 2-4 crisp sentences: what it is and its immediate significance "
            "in the excerpts."
        )
    elif action == "explain":
        target = sel or anc
        task = (
            f"Clarify what is happening in \"{target}\" in 1 short paragraph, grounding it in any directly "
            "relevant prior events shown in the excerpts."
        )
    elif action == "recap_chapter":
        task = (
            "Summarize the CURRENT CHAPTER events chronologically up to the final excerpt in 1-2 tight paragraphs. "
            "Use EARLIER STORY blocks only if needed to clarify who/what is referenced."
        )
    elif action == "chapter_story_fit":
        task = (
            "Explain concisely in 1-2 short paragraphs how the CURRENT CHAPTER connects to the EARLIER STORY "
            "events, motives, or ongoing plot threads."
        )
    elif action == "recap_story":
        task = (
            "Summarize the main plot arcs so far and where things currently stand in 2 concise paragraphs."
        )
    elif action == "follow_up":
        q_text = q_masked or sel or anc
        task = f"Answer this question directly in 2-4 concise sentences: \"{q_text}\""
    else:
        task = f"Answer concisely about '{q_masked or sel or anc}' using only the excerpts above."

    fu_hint = ""
    if include_followups:
        fu_hint = (
            "\n\nAfter your answer, add:\nFOLLOW_UPS:\n- <question 1>\n- <question 2>\n"
            "Keep each follow-up complete, under 7 words, and grounded ONLY in the excerpts "
            '(e.g. "Who sent the letter?", "Why trust Elena?").'
        )
    suffix = " /no_think" if disable_think_suffix else ""
    return f"{context_str}\n\nTASK: {task}{fu_hint}{suffix}"


class LocalAIClient:
    """OpenAI-compatible client tailored for LocalAI (supporting Qwen 9B, Qwen3-14B, etc.)."""

    EMBEDDING_IDENTIFIERS = ("embed", "bge-", "nomic-", "minilm", "e5-", "gte-")

    def __init__(
        self,
        base_url: str = "http://127.0.0.1:8080/v1",
        chat_model: str = "auto",
        model_preference: list[str] | None = None,
        api_key: str = "localai",
        timeout_s: float = 45.0,
        enable_entity_masking: bool = True,
    ) -> None:
        self.base_url = base_url.rstrip("/")
        self.chat_model = chat_model.strip() or "auto"
        self.model_preference = [m.strip() for m in (model_preference or ["qwen3-14b", "qwen2.5-9b-instruct", "qwen3-8b"]) if m.strip()]
        self.api_key = api_key
        self.timeout_s = timeout_s
        self.enable_entity_masking = enable_entity_masking

    @classmethod
    def _is_embedding_model(cls, model_id: str) -> bool:
        low = model_id.lower()
        return any(tok in low for tok in cls.EMBEDDING_IDENTIFIERS)

    def list_available_models(self) -> list[str]:
        """Query LocalAI `/v1/models` and return non-embedding model IDs."""
        url = f"{self.base_url}/models"
        req = urllib.request.Request(
            url,
            headers={"Authorization": f"Bearer {self.api_key}", "Accept": "application/json"},
            method="GET",
        )
        try:
            with urllib.request.urlopen(req, timeout=5.0) as resp:
                data = json.loads(resp.read().decode("utf-8"))
                models = [
                    str(item.get("id", ""))
                    for item in data.get("data", [])
                    if isinstance(item, dict) and item.get("id")
                ]
                return [m for m in models if not self._is_embedding_model(m)]
        except Exception:
            return []

    def resolve_active_model(self) -> str:
        """Select the active chat model in LocalAI without triggering unnecessary model reloads."""
        if self.chat_model.lower() != "auto":
            return self.chat_model

        available = self.list_available_models()
        if not available:
            return self.model_preference[0] if self.model_preference else "qwen3-14b"

        # Match against user's preference order (case-insensitive substring or exact match)
        avail_lower = {m.lower(): m for m in available}
        for pref in self.model_preference:
            pl = pref.lower()
            if pl in avail_lower:
                return avail_lower[pl]
            for m in available:
                if pl in m.lower():
                    return m

        return available[0]

    def generate_companion_response(
        self,
        action_type: str,
        excerpts: list[TextChunk],
        selected_text: str = "",
        anchor_text: str = "",
        question: str = "",
        earlier_excerpts: list[TextChunk] | None = None,
        book_title: str = "",
        book_author: str = "",
        progress_label: str = "",
    ) -> tuple[str, list[dict[str, str]], str]:
        """Return `(clean_answer, follow_ups, model_used)`."""
        if not excerpts and not earlier_excerpts:
            return "Not yet revealed up to this point in the book.", [], "none"

        action = (action_type or "who_is").strip().lower()
        max_chars, max_tokens = ACTION_BUDGETS.get(action, (750, 260))

        model = self.resolve_active_model()
        reasoning = is_reasoning_model(model)

        masker: EntityMasker | None = None
        if self.enable_entity_masking and action in ("who_is", "what_is", "explain", "follow_up"):
            masker = EntityMasker(
                focus_entity=selected_text or question,
                extra_entities=[w for w in (book_title, book_author) if w],
            )
            masker.learn_from_texts([c.text for c in (list(earlier_excerpts or []) + list(excerpts))])

        user_prompt = build_user_prompt(
            action_type=action,
            excerpts=excerpts,
            selected_text=selected_text,
            anchor_text=anchor_text,
            question=question,
            earlier_excerpts=earlier_excerpts,
            masker=masker,
            disable_think_suffix=reasoning,
            book_title=book_title,
            book_author=book_author,
            progress_label=progress_label,
            include_followups=True,
        )

        payload: dict[str, object] = {
            "model": model,
            "messages": [
                {"role": "system", "content": SYSTEM_PROMPT},
                {"role": "user", "content": user_prompt},
            ],
            "temperature": 0.1,
            "top_p": 0.85,
            "max_tokens": max_tokens,
        }
        if reasoning:
            payload["chat_template_kwargs"] = {"enable_thinking": False}

        raw_reply = self._post_chat_completions(payload)
        final_answer, follow_ups = parse_answer_and_followups(
            raw_reply,
            action_type=action,
            selected_text=selected_text,
            masker=masker,
            max_chars=max_chars,
        )
        if not final_answer:
            final_answer = "Not yet revealed up to this point in the book."
            follow_ups = []
        return final_answer, follow_ups, model

    def generate_companion_answer(
        self,
        action_type: str,
        excerpts: list[TextChunk],
        selected_text: str = "",
        anchor_text: str = "",
        book_title: str = "",
        book_author: str = "",
        progress_label: str = "",
    ) -> tuple[str, str]:
        """Return `(clean_answer, model_used)`."""
        ans, _fu, model = self.generate_companion_response(
            action_type=action_type,
            excerpts=excerpts,
            selected_text=selected_text,
            anchor_text=anchor_text,
            book_title=book_title,
            book_author=book_author,
            progress_label=progress_label,
        )
        return ans, model

    def _post_chat_completions(self, payload: dict[str, object]) -> str:
        url = f"{self.base_url}/chat/completions"
        body = json.dumps(payload).encode("utf-8")
        req = urllib.request.Request(
            url,
            data=body,
            headers={
                "Content-Type": "application/json",
                "Authorization": f"Bearer {self.api_key}",
            },
            method="POST",
        )
        with urllib.request.urlopen(req, timeout=self.timeout_s) as resp:
            data = json.loads(resp.read().decode("utf-8"))
        choices = data.get("choices") or []
        if not choices:
            return ""
        msg = choices[0].get("message") or {}
        return str(msg.get("content") or "")
