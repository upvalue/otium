# ✨ Language models

The [ext.llm](/reference/ext.llm/) library talks to language models over the
chat completions API, which OpenRouter, OpenAI, and most servers for local
models speak. It builds on [HTTP requests](http.md).

Each call makes one request and returns the model's reply. Everything else, such
as keeping conversation history or running tools in a loop, stays in your
program. The examples below build a small cooking helper that suggests meals and
checks a pantry. Because a model's wording varies from run to run, shown answers
are examples.

## Choosing a server

Start by creating a provider value that holds the server's base URL and any
credentials it needs.

[`llm/openrouter`](/reference/ext.llm/#openrouter) configures OpenRouter and
reads your key from the `OPENROUTER_API_KEY` environment variable. For another
host or a local server (such as Ollama or llama.cpp), use
[`llm/provider`](/reference/ext.llm/#provider) with the base URL before
`/chat/completions`, and an optional key if the server requires one.

```otium
(require ext.llm :as llm)

(def server (llm/openrouter))

;; Or a local server that needs no key:
;; (def server (llm/provider "http://localhost:11434/v1"))
```

Keep API keys in environment variables rather than writing them in source files.

## Asking a question

[`llm/stream`](/reference/ext.llm/#stream) sends a request table and returns the
finished reply. A request needs `:model` and `:messages`. Model names belong to
the server you talk to: OpenRouter uses names like `"openai/gpt-4o-mini"`, while
a local server uses whatever model names it has loaded.

Messages are tables in the API's JSON shape, with string keys.
[`llm/system`](/reference/ext.llm/#system) and
[`llm/user`](/reference/ext.llm/#user) build the two common kinds. Any other
option the API accepts can go in the request table as a keyword (hyphens become
underscores), such as `:max-tokens` or `:temperature`.

Pass a callback as the third argument to receive events as chunks arrive. For
`:text` events, `(event :text)` holds the next piece of the answer. At the end,
`llm/stream` returns a reply table, and [`llm/text`](/reference/ext.llm/#text)
pulls out the complete text.

```otium
(def reply
  (llm/stream server
              {:model "openai/gpt-4o-mini"
               :max-tokens 200
               :messages [(llm/system "You are a concise cooking helper.")
                          (llm/user "Give me a quick weeknight dinner with eggs and spinach.")]}
              (fn (event)
                (when (eq? (event :type) :text)
                  (display (event :text))
                  (flush-output-port)))))

(newline)
;; Example output:
;; Make a spinach frittata: saute the spinach in olive oil, pour in beaten eggs, and cook until set.

(llm/text reply)
;; => "Make a spinach frittata: saute the spinach in olive oil, pour in beaten eggs, and cook until set." (example)
```

The callback is optional; omit it when you only need the finished reply. See
[`llm/stream`](/reference/ext.llm/#stream) for the other event types and fields
on the reply table, such as `:usage` and `:finish-reason`.

## Holding a conversation

The chat completions API is stateless, so the model remembers nothing between
requests. To hold a conversation, keep an array of messages and send all of them
on each call.

After each turn, push `(reply :message)` onto the array as it is. Leaving the
table untouched preserves extra fields (such as tool calls or reasoning) that
the model may expect to see on the next turn.

```otium
(def messages
  [(llm/system "You are a concise cooking helper.")
   (llm/user "Give me a quick weeknight dinner with eggs and spinach.")])

(def first-reply
  (llm/stream server {:model "openai/gpt-4o-mini" :messages messages}))

(push! messages (first-reply :message))
(push! messages (llm/user "Make it dairy-free and add a side."))

(def second-reply
  (llm/stream server {:model "openai/gpt-4o-mini" :messages messages}))

(llm/text second-reply)
;; => "Cook the spinach frittata in olive oil without cheese, and serve it with toasted sourdough." (example)
```

## Letting the model call a tool

To let the model look up information from your program, describe a tool with
[`llm/tool`](/reference/ext.llm/#tool) and pass it in the request's `:tools`
array. `llm/tool` takes a name, a description, and a JSON Schema table
describing the arguments object.

When the model wants to use a tool,
[`llm/tool-calls`](/reference/ext.llm/#tool-calls) returns an array of call
tables, each with `:id`, `:name`, and `:arguments` (a parsed table). Because the
arguments come from the model, check them before using them:

- If the model produced invalid JSON or something other than an object,
  `:arguments` is `nil` and `:problem` says why.
- Even when JSON parses, check that expected fields are present and have the
  right types.
- Check `(reply :finish-reason)` for `"length"`, because a reply cut off by the
  token limit can end partway through a tool call.

To complete the turn, push `(reply :message)` onto `messages`, run each call,
push a [`llm/tool-result`](/reference/ext.llm/#tool-result) for each result, and
call `llm/stream` again. Repeat until the model stops asking for tools.

```otium
(def pantry
  {"eggs" "6 left"
   "spinach" "1 bag"
   "rice" "2 cups"
   "garlic" "1 bulb"})

(def check-pantry-tool
  (llm/tool "check_pantry"
            "Check whether an ingredient is in the pantry and how much is left."
            {"type" "object"
             "properties" {"ingredient" {"type" "string"
                                         "description" "Ingredient name in lowercase"}}
             "required" ["ingredient"]}))

(def (run-tool call)
  (let ((args (call :arguments)))
    (cond
      ((nil? args) (str "Invalid arguments: " (call :problem)))
      ((equal? (call :name) "check_pantry")
       (let ((item (get args "ingredient")))
         (if (string? item)
             (get pantry item "not in pantry")
             "Expected a string for ingredient.")))
      (else (str "Unknown tool: " (call :name))))))

(def (ask-with-tools server model messages tools on-event)
  (let loop ()
    (let ((reply (llm/stream server
                             {:model model :messages messages :tools tools}
                             on-event)))
      (push! messages (reply :message))
      (let ((calls (llm/tool-calls reply)))
        (if (or (empty? calls) (equal? (reply :finish-reason) "length"))
            reply
            (begin
              (for-each (fn (call)
                          (push! messages (llm/tool-result call (run-tool call))))
                        calls)
              (loop)))))))

(def chat
  [(llm/system "You are a cooking helper. Check the pantry before suggesting ingredients.")
   (llm/user "Can I make garlic fried rice?")])

(def answer
  (ask-with-tools server
                  "openai/gpt-4o-mini"
                  chat
                  [check-pantry-tool]
                  (fn (event)
                    (when (eq? (event :type) :text)
                      (display (event :text))
                      (flush-output-port)))))

(newline)
(llm/text answer)
;; => "You have rice, garlic, and eggs in the pantry, so you can make garlic fried rice." (example)
```

Returning an error string from `run-tool` when arguments are malformed lets the
model see what went wrong and try again on the next turn.

## When a request fails

A failed request raises a condition matched by
[`llm/error?`](/reference/ext.llm/#error?). Catch it with `try` and `catch` (see
[Errors and recovery](../guide/errors.md) for how conditions work).

The condition carries `(condition-message c)` along with fields describing the
failure: `:status` is the HTTP status code (or `nil` if the server could not be
reached), `:code` is the server's error name if it sent one, `:retry` says
whether asking again may help, and `:partial` holds a reply table with whatever
had arrived if the stream broke partway through.

```otium
(try
  (llm/stream server
              {:model "openai/gpt-4o-mini"
               :messages [(llm/user "Suggest a dessert.")]
               :retries 0})
  (catch (llm/error? c)
    (let ((partial (and (c :partial) (llm/text (c :partial)))))
      {:message (condition-message c)
       :status (c :status)
       :partial partial})))
;; => {:message "llm: Provider disconnected" :status 502 :partial "Try poached pears"} (example)
```

Some failures are retried automatically. By default, `llm/stream` tries up to 2
more times after a rate limit, a busy server, or a broken connection, waiting
between attempts. Pass `:retries` in the request to change that limit, or
`:retries 0` to turn retries off. Once any piece of a reply has arrived,
`llm/stream` does not retry, because your callback has already received output.

For a small complete command-line program that reads `OPENROUTER_API_KEY` or
`LLM_URL` and streams one answer, see `examples/ask.ot`.

<!-- generated from llm.md.spec sha256:ae2314dd4464944b40e77c6ada086071cb86f4ba9fd9fbaed25b255559ef0eca -->
