Add Light support:
- A new button in the menu lets you show floating icons at the position of each light in your cell
- They can be selected, moved and duplicated like any other object
- While moving a light: The Right thumbsticks X-Axis changes the lights radius

Grid Mode: 
- Bugfixes: Objects now align properly to the grid
- The 'Y' Key now toggles Grid Mode on & off 

3DUI Update:
- VR Editor now required 3DUI 0.10
- Requires 3DUI 0.10.4: element scale means the same thing at creation and at
  runtime there now, so the object handles and the sphere-select radius are sized
  against the corrected scale and look exactly as before

Fixes:
- The gallery can be put down with the trigger again; before, that press closed it
- Undoing a change after saving now sticks: the object no longer jumps back at the next game start
- "Reset Edits of current cell" also removes the edits from the INI files, so they no longer return at the next game start
- Loading a save clears the undo history; undo and redo no longer apply steps from the game before
- Resetting a cell also removes copies made in earlier sessions; copies you disabled are deleted from the save on the next load
- The added objects INI lists all your copies, not only the newest ones
