#!/usr/bin/env node
// What a creature is made of: one entry for everything that looks different, each with its stuff, its colour and its places. Whoever sees the picture chooses them: an agent, or ChatGPT. materials.sh finds each on the finished model and gives it its own shine.
//   node studio/bloodlathe/skill/scripts/materials.mjs --ask            the question as JSON, for whoever sees the picture
//   materials.mjs FOLDER FILE.json                                      takes the answer from there
//   materials.mjs FOLDER                                                asks the ChatGPT app. Ends with 3 if there is none
// Into FOLDER: materials.json, { materials: [{ name, made_of, colour, on, shine }] }. It may be changed by hand and laid on again in seconds: ./bloodlathe materials NAME
// brief.mjs and bodies.mjs ask the same within their own questions. studio/bloodlathe/stuff/told.blood knows the same words.
import { existsSync, readFileSync, writeFileSync } from 'node:fs'; import { join } from 'node:path'; import { pathToFileURL } from 'node:url'

export const STUFFS = ['skin', 'hide', 'scales', 'fur', 'hair', 'feathers', 'bone', 'bare metal', 'rusty metal', 'painted metal', 'cloth', 'silk', 'leather', 'wood', 'stone', 'plants', 'glass', 'wet']
export const PLACES = ['all', 'head', 'neck', 'chest', 'belly', 'hips', 'trunk', 'arms', 'upper arms', 'forearms', 'hands', 'legs', 'thighs', 'shins', 'feet', 'tail', 'wings', 'fins'], THINGS = ['pack', 'tool']
const text = description => ({ type: 'string', description }), one = (description, of) => ({ type: 'string', enum: of, description })
/** The question, as every form holds it. */
export const question = () => ({ type: 'array', description: 'What its surface is made of: 3 to 8 entries, one for everything that looks different, the largest first. Everything one sees belongs to one of them: bare skin, each garment, each kind of plate, straps, trim. Each is found on the finished model by its colour and its places, and then shines as that stuff does. Two that look alike, such as brown leather on brown hide, are only told apart by their places, so name those exactly',
  items: { type: 'object', additionalProperties: false, required: ['name', 'made_of', 'colour', 'on', 'shine'], properties: {
    name: text('A few words: "the steel breastplate"'),
    made_of: one('The stuff. skin for a person\'s or a goblin\'s bare skin, hide for the thick skin of an animal or a monster, painted metal for enamel and lacquer, where no bare metal shows, bone for horn, claws and shell too, plants for moss and leaves, wet for slime, blood and open mouths', STUFFS),
    colour: text('Its colour as it is painted in even light, as #rrggbb: the middle of it, not its brightest or darkest spot, and not the colour it would have when new'),
    on: { type: 'array', items: { type: 'string', enum: [...PLACES, ...THINGS] }, description: 'Where on the body it is, every place and no other. trunk is chest, belly and hips; arms and legs are without hands and feet, so name those too; the shoulders are upper arms. A snake, a worm or a body of segments: all. pack and tool are what it carries on its back and in its hand, if they are drawn by themselves' },
    shine: one('For its kind: dull for dusty, worn or sooty, shiny for polished, oiled or sweating', ['dull', 'usual', 'shiny']) } } })

/** The entries as they go into the file. Throws at what nobody could lay on. None: undefined. */
export function chosen(list) {
  if (list == null || Array.isArray(list) && !list.length) return undefined
  if (!Array.isArray(list)) throw Error('materials is a list of entries')
  return { materials: list.map((m, i) => {
    const which = `materials, entry ${i + 1}${m?.name ? ` (${m.name})` : ''}`, on = Array.isArray(m?.on) && !m.on.length ? ['all'] : m?.on ?? ['all']
    if (!STUFFS.includes(m?.made_of)) throw Error(`${which}: made_of is one of ${STUFFS.join(', ')}, and not "${m?.made_of}"`)
    if (!/^#[0-9a-f]{6}$/i.test(m.colour ?? '')) throw Error(`${which}: colour is #rrggbb, and not "${m.colour}"`)
    if (!Array.isArray(on)) throw Error(`${which}: on is a list of places: ${[...PLACES, ...THINGS].join(', ')}`)
    const no = on.find(w => ![...PLACES, ...THINGS, 'hat'].includes(w)); if (no !== undefined) throw Error(`${which}: on takes ${[...PLACES, ...THINGS].join(', ')}, and not "${no}"`)
    return { name: String(m.name ?? m.made_of), made_of: m.made_of, colour: m.colour.toLowerCase(), on, shine: ['dull', 'shiny'].includes(m.shine) ? m.shine : 'usual' }
  }) }
}
/** The same within a longer form. Whoever wrote the file can mend it; what ChatGPT answered is too dear to lose for one wrong word here, for this can be asked again at any time. */
export function taken(list, from) {
  try { return chosen(list) } catch (e) { if (from) throw e; console.log(`${e.message}. So it is built without: ./bloodlathe materials NAME asks again`); return undefined }
}
export const put = (folder, told) => writeFileSync(join(folder, 'materials.json'), JSON.stringify(told, null, 1) + '\n')

if (process.argv[1] && import.meta.url == pathToFileURL(process.argv[1]).href) {
  const stop = (t, c = 1) => { console.error(t); process.exit(c) }, [folder, file] = process.argv.slice(2), form = { type: 'object', additionalProperties: false, required: ['materials'], properties: { materials: question() } }
  if (folder == '--ask') { console.log(JSON.stringify(form, null, 1)); process.exit() }
  if (!folder) stop('materials.mjs --ask | materials.mjs FOLDER [FILE.json]')
  let a; if (file) { try { a = JSON.parse(readFileSync(file, 'utf8')) } catch (e) { stop(`${file}: ${e.message}`) } } else {
    const { answer, findCodex } = await import('../../../../tools/art/chatgpt.mjs'), codex = findCodex(), images = ['source/body.png', 'source/master.png'].map(f => join(folder, f)).filter(f => existsSync(f)).slice(0, 1)
    if (!codex || !images.length) process.exit(3)
    a = await answer({ codex, images, schema: form, prompt: 'The attached picture shows a creature for a game, or a sheet of it from several sides. We have it as a 3D model with these colours painted on. Say what its surface is made of, so that steel, cloth, leather and skin each catch the light in their own way. Nothing of the backdrop belongs to it, and no eyes.' })
  }
  let told; try { told = chosen(Array.isArray(a) ? a : a.materials) } catch (e) { stop(e.message) }
  if (!told) stop('No materials in it'); put(folder, told); console.log(`${join(folder, 'materials.json')}: ${told.materials.map(m => `${m.name}, ${m.made_of}`).join('; ')}`)
}
