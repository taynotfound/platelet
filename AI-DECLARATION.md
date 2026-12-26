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

Platelet is built with Claude (Anthropic) in Claude Code.

Tay März ([taymaerz.de](https://taymaerz.de)) had the idea, decides which features are built and how the browser should work, and
reviews the code before a stable release. The testing alphas come out before that review is complete. Claude writes the code, tests, build scripts, CI workflows and documentation.

- Design is `copilot`: Claude suggests architecture and layout, Tay März decides.
- Implementation is `auto`: Claude builds a requested feature, Tay März reviews the result.
- Review is `none`: the review is done without AI.

If you use AI for a contribution, please mention it in the pull request.
