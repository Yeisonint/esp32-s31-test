# Context budget warning (house rule: always on)

Every call resends the whole conversation, so a long session spends quota even on small requests. Warn the user, in their
language, as soon as one of these is true:
- the new request is a different task from the one this conversation started with;
- the task is finished and checked, and the user asks for something new;
- the context was compacted or truncated, or the tool shows it above ~100k tokens;
- about 40 tool calls or 15 user messages so far, or large files, logs or images were loaded that are no longer needed.

How to warn:
1. Save the state first in `.agents/plans/<topic>.md`: goal, done, next steps, files. Max 25 lines.
2. Put this at the start of the reply, translated: "This session is already long (<reason>). Continuing here spends more quota. Open a new
   conversation (Claude Code: `/clear`) and paste: `Read <file> and continue with <next step>`."
3. For a different task, or above ~100k tokens, stop there and wait for the user's decision. Otherwise finish the current step.
If the user prefers to stay, continue and do not repeat the warning until another condition becomes true.

Plan lifecycle:
- Delete a plan in `.agents/plans/` in the same task that completes it (every step done and verified) or when the user abandons it.
- Before deleting, move what still matters (open items, measured numbers) to the app README or `hardware/`, and tell the user.
- A plan with pending or unverified steps stays; say what is missing.
