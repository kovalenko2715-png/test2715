# Drawings

Good drawings are most of the work. A model is never better than they are.

`./bloodlathe orders NAME` prints the exact words for each one. `./bloodlathe orders NAME head` prints only that one. The words were tried and mended on many characters, so send them unchanged.

## Which image maker

It never has to understand 3D. It has to do four things:

| It must | Because |
|---|---|
| Take pictures as references | Every drawing is made from your picture, and each twin from its own sheet |
| Follow long, exact instructions | Eight views in a set order, arms out, eyes left empty in one exact colour |
| Keep one character the same across eight views | The outlines are cut against each other. Where they disagree, the body suffers |
| Redraw a sheet without moving its outlines | The twin gives the relief, and has to lie exactly over its sheet |

Give it at least 1774 × 887 for the wide sheets and 1254 × 1254 for the square ones. That is what the characters on the front page were made with. Larger is better, as long as the shape is right.

| | State |
|---|---|
| **ChatGPT Images**, through the ChatGPT app on a Mac, or `codex` on Linux and in WSL (not tried there with a real drawing yet) | Everything in this repository was drawn with it. `./bloodlathe make` orders by itself. It uses the image allowance of your plan and no API key. A sheet takes about a minute, and they run side by side |
| **Any other** | Untested. `./bloodlathe orders` prints words that are not tied to one maker. Try `body` first and look at it: if the eight views hold together, the rest usually does |

The quick first model of a person takes four pictures: `body`, `head` and the twin of each. Gloves, scales or fur on the hands add one, a hat, a pack or a tool one each, a robe two. `./bloodlathe better NAME` asks for the rest later: hands, feet and the other twins.

**Your agent needs eyes too.** Its model has to be able to look at pictures, both to describe your character and to judge the drawings. No other AI model is used.

## What it needs

| File in `studio/creatures/NAME/source/` | Shape | Shows |
|---|---|---|
| `master.png` | any | The picture you started with, eyes and all |
| `body.png` | 2:1 | The whole figure from eight sides, arms straight out, without hat or tools |
| `head.png` | 2:1 | The head alone from eight sides, larger |
| `foot.png` | 2:1 | A left shoe or boot. Not needed for bare feet |
| `hand.png` | 1:1 | A left hand from four sides. Only for gloves, scales, fur or paws |
| `hat.png` and other pieces | 2:1 | Things that are shaped by themselves |
| `robe-front.png`, `robe-back.png` | 1:1 | A loose robe, spread out flat with nobody in it |
| `NAME-normal.png` | like its sheet | The twin of each sheet: a normal map with the same outlines. Robes need none |

The picture on the [front page](../README.md#how-it-works) shows a full set.

## Look at each drawing

This is what a good one looks like. Small faults are fine for a first model: build it and see.

- **The same one figure in every cell,** at the same size and height, with empty margin around it. Nothing cut off.
- **The two three-quarter front views look in opposite directions.** This goes wrong most often.
- **Eyes are empty.** Flat magenta `#FF00FF` between the lids, with no shine and no rest of an eye. Magenta nowhere else.
- **Flat backdrop, even light.** No shadows, no text, no lines between the cells.
- **Arms straight out,** level with the shoulders, palms down.
- **Marks stay on their side.** A scar on the left cheek is on the left cheek in all views.
- **A twin has the same outlines as its sheet.** Clothes patterns must not show in it, folds must.

If a model came out wrong and you want to know which drawing did it, measure them:

```sh
./bloodlathe check NAME
```

It says how much of each sheet fits no common shape. Up to 5 % is fine. Above 7 % it says NOT GOOD, and which side spoils it if one does. It is a remark: nothing stops a build.

## When a drawing is wrong

Move it away and order that one again. What is there is never ordered or overwritten, so its place has to be empty:

```sh
mkdir -p studio/creatures/NAME/source/old
mv studio/creatures/NAME/source/head.png studio/creatures/NAME/source/old/
./bloodlathe orders NAME head
```

If the same thing goes wrong twice, change the words in `"sheets"` of `brief.json`. Say it plainly, with sides: "the scar is on HIS LEFT cheek, picture RIGHT in the front view". A new head or body needs a new twin as well.

- **Clothes hide the body.** Wide sleeves hide the arm. Order a loose robe as a [robe](character-files.md#robes-and-long-hair) and let the body wear what is close to the skin.
- **Long horns** leave no common shape for the sides of a head. Make them shorter, or shape them as a piece of their own.
- **Violet or blue characters** disappear into the blue backdrop. Set `"backdrop": "orange #d06a10"` in `"sheets"`.

## Sharp cloth, hide and metal

On the body sheet a person is only about two dots to the centimetre, so a first build looks blurred close up. A larger texture can't mend that. After `./bloodlathe better NAME`, the painted body is photographed, drawn again in fine detail and painted once more, with about ten dots to the centimetre and a texture of 4096:

```sh
./bloodlathe sharpen NAME
```

- **With the ChatGPT app on a Mac, or a signed-in `codex` on Linux,** it does all of it. That takes six more drawings for a person or machine, and four for a beast.
- **Everywhere else** it takes the photographs and prints the words for each drawing. Attach the pictures in the order given, the photograph first, save each as `studio/creatures/NAME/close/VIEW.png`, front and back before the others, and run the same command again.
- **The outline has to stay where it is.** The build measures it: under 2 % off is good. Over 8 %, that drawing is left out and the build says NOT GOOD. Delete it and run the command again.
- **After a change to the body or its sheets,** delete `studio/creatures/NAME/close/` and sharpen again, or the drawings no longer fit.
- Head, hands and feet keep the paint of their own sheets. Of a beast only the trunk is drawn again. A chain doesn't need it.

The finished file grows from about 5 to about 10 MB.

### Closer still

For a person who is seen from close by, such as the hero of a game, or somebody in armour:

```sh
./bloodlathe closer NAME      # after sharpen
```

It lays on what `sharpen` had drawn, photographs the chest, the upper back, the belt, the seat, the knees and the shoulders once more from twice as near, and has these six drawn again. Each drawing goes by its finished neighbours, so the seams meet. The shoulders are seen from above, where no other drawing looks. In the build, these places get twice as much of the texture as the rest.

- Six more drawings, then a longer build: about 12 minutes on an M3 with 16 GB. Have 5 GB of disk free. The file may grow to 12 MB.
- **It stops first if one of the earlier six was left out,** because that place would stay blurred beside the sharp ones. It names the drawing and orders nothing. Have that one drawn again, or go on with `./bloodlathe closer NAME anyway`.
- Everything said above about the outline and about making the drawings yourself holds here too.
- Not for machines, animals or beasts yet.

**Somebody in armour** is asked for hard plates, rims and rivets, and for threads only where there is cloth. The questions about the picture ask for it. A character you began earlier: add `"armour": true` to its `brief.json`, on a line of its own beside `"identity"`.
