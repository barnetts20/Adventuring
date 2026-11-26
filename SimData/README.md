# SimData

Content for the headless combat sim: cards, monsters, weapons, armor and
character presets, stored as JSON so it diffs cleanly in git.

The sim reads this folder from the project directory at runtime
(`FPaths::ProjectDir() / TEXT("SimData")`). Editor Data Assets that export to
the same structs come later.
