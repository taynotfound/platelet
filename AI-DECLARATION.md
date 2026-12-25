---
version: "0.1.2"
level: auto
processes:
  design: copilot
  implementation: auto
  testing: auto
  documentation: auto
  review: none
  deployment: auto
---

This format is based on [AI-DECLARATION.md](https://ai-declaration.md/en/0.1.2).

## Notes

- Platelet is built with Claude (Anthropic), working as a coding agent in Claude Code, at times with several agents
  at once on separate features.
- **The human side:** Tay März ([taymaerz.de](https://taymaerz.de)) had the idea, asks for the features, decides on
  the direction (the language, Material 3, which engine draws what, what is built in, the licence), and looks at all
  of the code and approves it before anything goes live.
- **The AI side:** the code, the tests, the build and packaging scripts, the CI workflows and the documentation,
  written on request.
- **Design** is `copilot`: the AI proposes the architecture and how things look, and the human directs and decides.
- **Implementation** is `auto`: the AI carries a requested feature through to the end by itself; the human reviews the
  result.
- **Review** is `none`: the human reviews the code without AI help.
- **Contributors:** if you use AI for a contribution, please say so in the pull request.
