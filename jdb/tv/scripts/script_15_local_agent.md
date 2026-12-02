---
title: Train jdBasic - Lesson 15 - A Local Agent in BASIC
hook: An AI agent in BASIC, offline, no API key
tags: jdbasic, basic, ai agent, local llm, llama.cpp, qwen, tool calling, rag, offline ai, lesson-15
---

Lesson 15 of Train jdBasic - we build an agent: a program that gets a task, picks a tool, uses it, reads the result and keeps going until the task is done. Everything runs on your own machine: a GGUF model file, llama.cpp inside jdBasic, no cloud and no API key.

## What you'll learn

- `AI.LOAD_LLM(path$, n_ctx)` loads a local model, `AI.CHAT$` asks it
- `AI.CHAT_JSON` makes the model answer with valid JSON and returns the parsed map
- Tools are plain `FUNC`s in a map of function references (`Calc@`), called by name
- The agent loop: ask, call the tool the model names, send the result back as the observation, stop on `finish`
- Strict tools (a file reader confined to one folder, a calculator that takes only arithmetic) keep a wrong guess harmless
- Model size matters: Qwen 2.5 7B solves the demo task, the 3B model slips on it

## Code from the lesson

```basic
DIM tools AS MAP = {"read_file": ReadFile@, "calc": Calc@, "lookup": Lookup@}

DIM message$ = "Task: " + task$
FOR turn = 1 TO max_steps
    DIM step_obj AS MAP = AI.CHAT_JSON(llm, message$)
    DIM tool$ = "" + (step_obj{"tool"} ?? "")
    DIM input$ = "" + (step_obj{"input"} ?? "")
    IF tool$ = "finish" THEN
        PRINT "ANSWER  "; input$
        EXITFOR
    ENDIF
    DIM observation$ = "error: unknown tool " + tool$
    IF MAP.EXISTS(tools, tool$) THEN
        DIM fn AS VARIANT = tools{tool$}
        observation$ = fn(input$)
    ENDIF
    message$ = "Observation: " + observation$
NEXT turn
```

The full program is `jdb/demos/ai/local_agent.jdb` in the repository, with its work folder of an order and three supplier notes. It needs a jdBasic build with the LLM feature and the models Qwen 2.5 7B Instruct (Q4_K_M) and nomic-embed-text v1.5 under `models/`.

## Next up

Lesson 16 - more tools for the agent.

## Links

- jdBasic source + scripts: https://github.com/AtomiJD/jdBasic
- Full playlist: https://www.youtube.com/playlist?list=PLowaSH4O3MGq-veO7qSIp-9EntEjY_iPZ
