---
title: "Language models"
prompt: |
  Write a guide to calling language models with `ext.llm`, for a programmer who knows
  some Lisp and is learning Otium. They should come away able to ask a question and
  show the answer as it arrives, hold a conversation, let the model use a function of
  theirs, and handle a request that fails.
---

## Theme

The examples build a cook's helper that suggests meals and can look in the pantry.

Never call a real model, and never use an API key, to check an example. Check them
against a small server in the same program that answers with server-sent events, on
`tcp:127.0.0.1:0` with `otium.socket`, and don't show that server on the page.
`tests/llm/tests.py` shows the format. A model's answers differ each time, so mark them
as examples.

## Cover

Open with what the library talks to: the chat completions API, which OpenRouter,
OpenAI and most servers for local models speak. It makes one request at a time and
leaves the rest to the program.

Then, in order:

1. Choose a server: `openrouter`, which takes the key from the environment, or
   `provider` with a URL, such as one for a local model. Say not to write a key in the
   source.
2. Ask a question with `stream`, and print the text as it arrives. The complete reply
   comes back at the end. Use the model name `openai/gpt-4o-mini`, and say that the names
   belong to the server.
3. A conversation. The model remembers nothing, so each request carries every message so
   far. Push the reply's `:message` onto the array as it is.
4. Tools: describe one, look for calls in the reply, run them, send the results back and
   ask again until there are no more calls. Show the whole loop in one function, with a
   pantry lookup as the tool. The arguments come from the model, so check them before
   use, including when they couldn't be read.
5. When it goes wrong: catch the error, and what it knows, such as the status and the
   part of the answer that had arrived. Some failures are tried again by themselves.
   Link to [Errors and recovery](../guide/errors.md).

Mention in a sentence that more of the API's options can go in the request, with an
example such as `:max-tokens`. Point to `examples/ask.ot` for a small complete program.
Link to [HTTP requests](http.md), which this is built on.
