v3.112.16 Git upload fix (firmware version unchanged)

Extract into repository root (where TamaPoke.ino lives). Include hidden .gitignore and .github.
The new catalog was ignored by Git; this fix explicitly allows and checks it.

Git command example:
  git add .gitignore .github/workflows/main.yml GITHUB_WORKFLOW_COPY.txt data/digimon/rom_expansion.json
  git ls-files --error-unmatch data/digimon/rom_expansion.json
  git commit -m "Track ROM expansion catalog"
  git push
Then launch a NEW workflow run on the updated branch.

Validated: ordinary git add in a fresh local repository tracks all 3 required JSONs; DGI remains ignored. Actual preflight workflow ran successfully including 3850 branch/gate cases, stability, growth and simplified system checks. All workflow run blocks passed bash -n. Workflow mirror and release storage policy passed. ESP32 compilation and full remote CI were not run.
No firmware or sprite data changed.
