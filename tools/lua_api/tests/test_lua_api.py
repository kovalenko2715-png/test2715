# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""tools/lua_api (S23 AC19): the JSON is well formed and deterministic, every binding resolves,
the emitters read only it, the completion keeps what the regex parser knew, and the Lua doc test
passes on the repository's docs and fails with file:line on a bad one.

    cd tools && python3 -m unittest discover -s lua_api/tests -t .      (or python3 -m pytest lua_api/tests)
"""

import os
import re
import sys
import tempfile
import unittest

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..', '..'))
if not __package__:  # tools/check-changed runs this file directly with python3 -I
    sys.path.insert(0, os.path.join(REPO, 'tools'))

from lua_api import doctest, extract, parser, stubs, suggestions  # noqa: E402
BINDINGS = os.path.join(REPO, 'engine', 'core', 'script', 'binding')
CORE = os.path.join(REPO, 'engine', 'core')
FIXTURES = os.path.join(os.path.dirname(__file__), 'fixtures')

_API = None
_BUILDER = None


def api():
    global _API
    if _API is None:
        _API = extract.extract(BINDINGS, CORE, 'test')
    return _API


def builder():
    global _BUILDER
    if _BUILDER is None:
        _BUILDER = extract.build(BINDINGS, CORE)
    return _BUILDER


# a pointer to a math value: LuaBridge passes nil as nullptr and one value where the C++ reads
# several (S95 REQ-2: Quaternion(nil) crashed, Quaternion(Vector3) read past it)
_RAW_MATH_POINTER = re.compile(r'\b(?:Vector[234]|Matrix[34]|Quaternion)\s*\*')


def raw_math_pointer_params(bd):
    """`file:line Class.member type` for every Lua-callable parameter of a raw math pointer
    type: constructor signatures and the arguments of functions (a method's self excluded)"""
    found = []

    def where(call):
        return f'{os.path.relpath(call.src.path, REPO)}:{call.line}'

    for c in bd.b.classes:
        for call in c.ctors:
            targs = list(call.targs) or [t for t in (bd.lambda_ctor_targ(a) for a in call.args) if t is not None]
            for targ in targs:
                text = parser.join_tokens(targ)
                if _RAW_MATH_POINTER.search(text):
                    found.append(f'{where(call)} {c.name} constructor {text}')
        for m in c.members:
            for params, _ret, _defaults in getattr(m, 'cpp_sigs', []):
                for cpp_type, _name in params:
                    if _RAW_MATH_POINTER.search(cpp_type):
                        found.append(f'{where(m.call)} {c.name}.{m.name} {cpp_type}')
    return found


def check_schema(test, data):
    """The fields of S23 R29's schema, with their types"""
    test.assertEqual(data['format'], 'jasper-lua-api')
    test.assertEqual(data['formatVersion'], 1)
    for key, kind in (('engineVersion', str), ('hash', str), ('classes', list), ('enums', list), ('globals', list),
                      ('events', list), ('unresolved', list)):
        test.assertIsInstance(data[key], kind, key)
    test.assertRegex(data['hash'], r'^[0-9a-f]{64}$')
    for c in data['classes']:
        for key, kind in (('name', str), ('cpp', str), ('file', str), ('line', int), ('doc', list), ('constructors', list),
                          ('methods', list), ('properties', list), ('cppOnlyMethods', list)):
            test.assertIsInstance(c[key], kind, f'{c.get("name")}.{key}')
        test.assertTrue(c['base'] is None or isinstance(c['base'], str))
        for m in c['methods']:
            test.assertIsInstance(m['name'], str)
            test.assertIsInstance(m['static'], bool)
            for o in m['overloads']:
                test.assertIsInstance(o['returns'], list)
                for p in o['params']:
                    test.assertEqual(set(p) - {'description'}, {'name', 'type', 'optional'})
        for p in c['properties']:
            for key in ('name', 'type'):
                test.assertIsInstance(p[key], str)
            for key in ('readonly', 'static', 'copy'):
                test.assertIsInstance(p[key], bool)
    for en in data['enums']:
        test.assertIsInstance(en['name'], str)
        for v in en['values']:
            test.assertIsInstance(v['name'], str)


class LuaApiJson(unittest.TestCase):

    def test_schema(self):
        check_schema(self, api())
        names = {c['name'] for c in api()['classes']}
        for expected in ('Vector3', 'Engine', 'GameObject', 'Scene', 'UIElement', 'Input'):
            self.assertIn(expected, names)

    def test_deterministic(self):
        # Parse twice. The editor version is recorded but must not affect the API or its hash.
        other = extract.extract(BINDINGS, CORE, 'another-version')
        self.assertEqual(api()['hash'], other['hash'])
        self.assertEqual(other['engineVersion'], 'another-version')
        self.assertEqual(extract.dumps(api()), extract.dumps(dict(other, engineVersion='test')))

    def test_nothing_unresolved(self):
        self.assertEqual(api()['unresolved'], [])

    def test_scene_ambient_occlusion(self):
        scene = next(c for c in api()['classes'] if c['name'] == 'Scene')
        properties = {p['name']: p for p in scene['properties']}
        enums = {e['name']: e for e in api()['enums']}
        for name, choices in (('SSAOMethod', ['CLASSIC', 'CORTAO']),
                              ('SSAOQuality', ['LOW', 'MEDIUM', 'HIGH']),
                              ('SSAOCombine', ['MULTIPLY', 'MINIMUM'])):
            self.assertTrue(enums[name]['doc'], name)
            values = [(v['value'], v['name']) for v in enums[name]['values']]
            self.assertEqual(values, list(enumerate(choices)), name)
        expected = {'ssaoMethod': 'SSAOMethod', 'ssaoQuality': 'SSAOQuality', 'ssaoCombine': 'SSAOCombine',
                    'ssaoEnabled': 'boolean', 'ssaoBentNormals': 'boolean', 'ssaoTemporal': 'boolean',
                    'ssaoHalfResolution': 'boolean', 'ssaoDepthPyramid': 'boolean', 'ssaoDebug': 'boolean',
                    'ssaoRadius': 'number', 'ssaoIntensity': 'number', 'ssaoBias': 'number'}
        for name, kind in expected.items():
            prop = properties[name]
            self.assertEqual(prop['type'], kind, name)
            self.assertFalse(prop['readonly'], name)
            self.assertTrue(prop['doc'], name)

    def test_anime_split_text_shapes(self):
        classes = {c['name']: c for c in api()['classes']}
        anime = classes['anime']
        split = next((m for m in anime['methods'] if m['name'] == 'splitText'), None)
        self.assertIsNotNone(split)
        self.assertEqual(split['overloads'][0]['returns'], ['AnimeTextSplitter'])
        self.assertEqual(split['overloads'][0]['params'][1]['type'], 'AnimeSplitTextParams')
        splitter = classes['AnimeTextSplitter']
        properties = {p['name']: p['type'] for p in splitter['properties']}
        for name in ('chars', 'words', 'lines'):
            self.assertEqual(properties[name], 'UIElement[]')
        for name in ('split', 'refresh', 'revert'):
            method = next(m for m in splitter['methods'] if m['name'] == name)
            self.assertEqual(method['overloads'][0]['returns'], ['AnimeTextSplitter'])

    def test_round_trip_through_a_file(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, 'lua-api.json')
            extract.write_if_changed(path, extract.dumps(api()))
            loaded = extract.load(path)
            self.assertEqual(loaded['hash'], api()['hash'])
            self.assertEqual(extract.content_hash(loaded), api()['hash'])

    def test_vector3(self):
        v3 = next(c for c in api()['classes'] if c['name'] == 'Vector3')
        self.assertTrue(v3['constructors'])
        self.assertIn('length', {m['name'] for m in v3['methods']})
        self.assertIn('x', {p['name'] for p in v3['properties']})
        self.assertTrue(v3['file'].endswith('.cpp'))
        self.assertGreater(v3['line'], 0)

    def test_modules(self):
        """S34 D4: each binding names the optional modules it is compiled under"""
        classes = {c['name']: c for c in api()['classes']}

        def member(cls, name):
            return next(m for m in classes[cls]['methods'] + classes[cls]['properties'] if m['name'] == name)

        self.assertEqual(classes['UIDocument']['modules'], ['htmlui'])
        self.assertEqual(classes['anime']['modules'], ['htmlui'])
        self.assertEqual(classes['Rigidbody']['modules'], ['physics3d'])
        self.assertEqual(classes['Rigidbody2D']['modules'], ['physics2d'])
        # T6 R73: the Voxel Volume's Lua needs the voxel module
        for name in ('VoxelVolume', 'VoxelShape', 'VoxelEditReport', 'VoxelRayHit', 'VoxelMaterialHit', 'VoxelVolumeStats'):
            self.assertEqual(classes[name]['modules'], ['voxel'], name)
        # T4 R47: the Terrain World's Lua needs the terrainworld module
        self.assertEqual(classes['TerrainWorld']['modules'], ['terrainworld'])
        self.assertEqual(classes['Vector3']['modules'], [])
        self.assertEqual(classes['GameObject']['modules'], [])
        # members under a module's condition on classes outside it
        self.assertEqual(member('GameObject', 'getRigidbody')['modules'], ['physics3d'])
        self.assertEqual(member('GameObject', 'getTerrainWorld')['modules'], ['terrainworld'])
        self.assertEqual(member('InputActions', 'bindVirtualStick')['modules'], ['htmlui'])
        self.assertEqual(member('UIElement', 'canPlayType')['modules'], ['video'])
        self.assertEqual(member('GameObject', 'setPosition')['modules'], [])
        enums = {e['name']: e for e in api()['enums']}
        self.assertEqual(enums['Joint3DType']['modules'], ['physics3d'])
        # the sound layer's names, which ModuleUsage reads to keep the module in a Compile build
        self.assertEqual(classes['Audio']['modules'], ['soundlayer'])
        self.assertEqual(classes['SoundHandle']['modules'], ['soundlayer'])
        self.assertEqual(enums['AudioPlayOn']['modules'], ['soundlayer'])
        # T2 R43, AC34: the noise API, which ModuleUsage reads the same way
        for name in ('Noise', 'NoiseGraph', 'NoiseGrid', 'NoiseGridTask'):
            self.assertEqual(classes[name]['modules'], ['noise'], name)
        self.assertEqual(member('Noise', 'perlin')['modules'], ['noise'])
        # T1 R54: a Terrain's writes are the runtime terrain edit module's, its queries the core's
        for name in ('applyOps', 'setHeights', 'getHeights', 'setRuntimeUploadBudget'):
            self.assertEqual(member('Terrain', name)['modules'], ['terrainedit'], name)
        for name in ('getHeightAt', 'raycast', 'allowRuntimeEdits'):
            self.assertEqual(member('Terrain', name)['modules'], [], name)
        # the music (S39 R19): every name on the soundlayer class
        audio = {m['name'] for m in classes['Audio']['methods'] + classes['Audio']['properties']}
        for name in ('playMusic', 'stopMusic', 'advanceMusic', 'playStinger', 'getMusic', 'getMusicTime', 'getMusicPosition',
                     'getMusicSmoothTime', 'getMusicSmoothPosition', 'onMusicBeat', 'onMusicSection'):
            self.assertIn(name, audio)
            self.assertTrue(set(member('Audio', name)['modules']) <= {'soundlayer'}, name)
        for c in classes.values():
            for key in ('modules',):
                self.assertIsInstance(c[key], list)
                for m in c['methods'] + c['properties']:
                    self.assertTrue(set(m['modules']) <= {'htmlui', 'video', 'physics2d', 'physics3d', 'soundlayer', 'noise', 'voxel', 'terrainworld', 'terrainedit', 'dialogue', 'inputscripts'}, m['name'])


class BindingLint(unittest.TestCase):

    def test_no_raw_math_pointer_parameters(self):
        """S95 AC-3: no binding takes a pointer to a Vector, Matrix or Quaternion"""
        self.assertEqual(raw_math_pointer_params(builder()), [])

    def test_raw_math_pointer_check_sees_bindings(self):
        """the check reads the C++ parameter types it looks at"""
        quaternion = next(c for c in builder().b.classes if c.name == 'Quaternion')
        from_axes = next(m for m in quaternion.members if m.name == 'fromAxes')
        types = [t for params, _, _ in from_axes.cpp_sigs for t, _ in params]
        self.assertEqual(types, ['const Vector3&'] * 3)
        self.assertTrue(_RAW_MATH_POINTER.search('void(const Vector3*)'))
        self.assertTrue(_RAW_MATH_POINTER.search('const Matrix4 *'))
        self.assertFalse(_RAW_MATH_POINTER.search('const Vector3&'))


class Emitters(unittest.TestCase):

    def test_stubs(self):
        with tempfile.TemporaryDirectory() as tmp:
            files, emitter = stubs.write_stubs(api(), os.path.join(tmp, 'stubs.h'), os.path.join(tmp, 'lua'))
            self.assertIn('Vector3.lua', files)
            self.assertIn('Globals.lua', files)
            self.assertIn('onReload', files['Script.lua'])
            self.assertIn('ScriptReloadInfo', files['Script.lua'])
            self.assertIn('function Editor.call(tool, args, callback) end', files['EditorScript.lua'])
            self.assertIn('function anime.createDrawable(targets, start, finish) end', files['anime.lua'])
            self.assertRegex(files['CancellableEvent.lua'], r'---@nodiscard\n(---@[^\n]*\n)*function CancellableEvent:invoke\(')
            self.assertNotIn('---@nodiscard', files['Event.lua'])
            # a layer by index or name (docs/specs/mesh-space-rotation.md AC13)
            self.assertIn('---@param layer integer|string\n---@param enabled boolean\nfunction Animator:setLayerMeshSpaceRotation(layer, enabled) end',
                          files['Animator.lua'])
            self.assertIn('function Animator:getLayerMeshSpaceRotation(layer) end', files['Animator.lua'])
            self.assertIn('HtmlUITypes.lua', files)
            self.assertFalse(any('-- unresolved:' in text for text in files.values()))
            self.assertTrue(os.path.exists(os.path.join(tmp, 'lua', stubs.LUALS_PLUGIN_NAME)))
            self.assertIn('GameObject', emitter.entity_handle_classes())
            with open(os.path.join(tmp, 'stubs.h'), encoding='utf-8') as f:
                header = f.read()
            self.assertIn('stubFiles[]', header)
            self.assertIn('entityHandleClasses[]', header)

    # What the regex parser listed wrongly, so the one parser has it differently or not at all:
    #  - static properties bound with a lambda (Input.KEY_A, AABB.BoxType) were 'Event's; they are
    #    constants ('Constant'), the one parser's real events stay 'Event';
    #  - its C++ methods came from the first C++ class of the same name in any header: the Lua
    #    AssetRef is ScriptAssetRef (not asset/AssetRef.h), Image and Text are the scene UI classes
    #    (not htmlui's DecoratorCommon Image or CssAst Text).
    REGEX_FALSE_CPP_METHODS = {
        'AssetRef': {'clear', 'empty', 'isSet', 'path', 'set'},
        'Image': {'colour', 'hasIntrinsicSize', 'intrinsicSize', 'isSvg', 'texture', 'tintsWithColor'},
        'Text': {'compare', 'str', 'substr'},
    }

    # What later specs changed on purpose since the snapshot (the API's history, not the parser's):
    #  - S20 replaced the particle system: the legacy component's fields and the Lua classes of its
    #    initializers, modifiers and colour gradient are gone (deprecated setters stay on the
    #    ParticleSystem object, S20 D9), and so is ActionSystem::particleActionReset;
    #  - the lattice merge moved setTimes/setEasings/setEasing to KeyframeTracks, where every
    #    tracks class inherits them (a base class's member counts for the derived one);
    #  - mobile-shipping retired built-in AdMob (ads go through the native bridge).
    ADMOB_SYSTEM_STATICS = {'initializeAdMob', 'setMaxAdContentRating', 'loadInterstitialAd', 'isInterstitialAdLoaded',
                            'showInterstitialAd'}
    S20_LEGACY_PARTICLE_FIELDS = {
        'accelerationInitializer', 'accelerationModifier', 'alphaInitializer', 'alphaModifier', 'bursts',
        'colorGradient', 'colorInitializer', 'colorModifier', 'currentBurst', 'emitter', 'lastUsedParticle',
        'lifeInitializer', 'localSpace', 'loop', 'maxPerUpdate', 'newParticlesCount', 'positionInitializer',
        'positionModifier', 'rate', 'rotationInitializer', 'rotationModifier', 'scaleInitializer',
        'scaleModifier', 'sizeInitializer', 'sizeModifier', 'spriteInitializer', 'spriteModifier',
        'velocityInitializer', 'velocityModifier'}

    @classmethod
    def removed_on_purpose(cls, kind, parent, name):
        owner = parent or name
        if re.fullmatch(r'Particle\w*(Initializer|Modifier)|ParticleColorGradient', owner):
            return True
        if parent == 'ParticleSystemComponent' and kind == 'Property' and name in cls.S20_LEGACY_PARTICLE_FIELDS:
            return True
        if owner == 'AdMobRating' or (parent == 'System' and name in cls.ADMOB_SYSTEM_STATICS):
            return True
        # SYNC#4: upstream's collider vectors replaced PhysicsSystem::loadCollider2D
        return (kind, parent, name) in (('CppMethod', 'ActionSystem', 'particleActionReset'),
                                        ('CppMethod', 'PhysicsSystem', 'loadCollider2D'))

    def test_suggestions_keep_what_the_regex_parser_knew(self):
        """generate_api_suggestions.py's symbols at its deletion (fixtures/regex_symbols.txt: kind
        parent name): the one parser's completion has every one of them, but for the regex
        parser's mistakes and the later API changes above"""
        new = {(k, parent, name) for name, k, _, parent in suggestions.symbols(api())}
        bases = {c['name']: c.get('base') for c in api()['classes']}

        def known(kind, parent, name):
            seen = set()
            while parent and parent not in seen:
                if (kind, parent, name) in new:
                    return True
                seen.add(parent)
                parent = bases.get(parent)
            return False
        missing = []
        with open(os.path.join(FIXTURES, 'regex_symbols.txt'), encoding='utf-8') as f:
            for line in f:
                line = line.rstrip('\n')
                if not line or line.startswith('#'):
                    continue
                kind, parent, name = line.split('\t')
                if (kind, parent, name) in new or known(kind, parent, name):
                    continue
                if self.removed_on_purpose(kind, parent, name):
                    continue
                if kind == 'Event' and ('Constant', parent, name) in new:
                    continue
                if kind == 'CppMethod' and name in self.REGEX_FALSE_CPP_METHODS.get(parent, ()):
                    continue
                # a C++-only method since bound to Lua (SYNC#4: Rigidbody.setType, System.syncFileSystem...)
                if kind == 'CppMethod' and any(known(k, parent, name) for k in ('Method', 'StaticMethod', 'Property', 'StaticProperty')):
                    continue
                missing.append(line)
        self.assertEqual(missing, [], 'symbols the regex parser listed and the one parser does not')

    def test_sprite_sheets_and_atlases(self):
        """S45 R36 (AC17): the API lists Sprite.drawMode and its SpriteDrawMode values, and the sheet
        members an atlas is used through (Sprite.sheet/frameName/frameCount, SpriteSheet.load/getFrame)"""
        classes = {c['name']: c for c in api()['classes']}
        enums = {e['name']: e for e in api()['enums']}
        sprite = {p['name'] for p in classes['Sprite']['properties']}
        self.assertTrue({'drawMode', 'sheet', 'frame', 'frameName', 'frameCount'} <= sprite, sprite)
        self.assertEqual([v['name'] for v in enums['SpriteDrawMode']['values']], ['SIMPLE', 'SLICED'])
        sheet = classes['SpriteSheet']
        self.assertTrue({'load', 'getFrame', 'findFrame'} <= {m['name'] for m in sheet['methods']})
        self.assertIn('frameCount', {p['name'] for p in sheet['properties']})
        self.assertTrue(any(m['name'] == 'load' and m['static'] for m in sheet['methods']), 'SpriteSheet.load is static')

    def test_svg_api_signatures(self):
        classes = {c['name']: c for c in api()['classes']}
        methods = {m['name']: m for m in classes['anime']['methods']}
        expected = {'createDrawable': 'UIElement[]', 'morphTo': 'AnimeStagger', 'createMotionPath': 'AnimeMotionPath|nil'}
        for name, result in expected.items():
            self.assertIn(name, methods)
            self.assertTrue(methods[name]['static'])
            overload = methods[name]['overloads'][0]
            self.assertEqual(overload['returns'], [result])
            self.assertEqual(overload['params'][0]['type'], 'AnimeTargets')
            self.assertTrue(all(parameter['optional'] for parameter in overload['params'][1:]))

    def test_pixel_particles(self):
        """S49 R40 (AC12): ps.pixelArt, ps.simulationMode, ps:getAnalyticParticle, and setRamp on a
        module's colour (ParticleSystemGradient, live) and on a MinMaxGradient value"""
        classes = {c['name']: c for c in api()['classes']}
        ps = classes['ParticleSystem']
        props = {p['name']: p for p in ps['properties']}
        self.assertEqual(props['pixelArt']['type'], 'ParticleSystemPixelArtModule')
        self.assertIn('simulationMode', props)
        self.assertIn('getAnalyticParticle', {m['name'] for m in ps['methods']})
        self.assertIn('setRamp', {m['name'] for m in classes['ParticleSystemGradient']['methods']})
        gradient = classes['MinMaxGradient']
        self.assertIn('setRamp', {m['name'] for m in gradient['methods']})
        self.assertTrue({'ramp', 'rampSteps', 'rampReverse', 'rampBias'} <= {p['name'] for p in gradient['properties']})

    def test_nodiscard_flag(self):
        """The JSON marks the result of CancellableEvent:invoke (cancellable-prioritised-events R9, R32)"""
        classes = {c['name']: c for c in api()['classes']}

        def method(cls, name):
            return next(m for m in classes[cls]['methods'] if m['name'] == name)
        self.assertTrue(method('CancellableEvent', 'invoke').get('nodiscard'))
        self.assertNotIn('nodiscard', method('Event', 'invoke'))

    def test_lua_only_marked(self):
        """C++ completion offers Engine::deltatime only if C++ has it (Doriax 755972f92): a static
        property backed by an accessor or a lambda, and a method bound to a helper, are Lua only"""
        classes = {c['name']: c for c in api()['classes']}

        def prop(cls, name):
            return next(p for p in classes[cls]['properties'] if p['name'] == name)

        def method(cls, name):
            return next(m for m in classes[cls]['methods'] if m['name'] == name)
        self.assertTrue(prop('Engine', 'deltatime').get('luaOnly'))
        self.assertTrue(prop('Input', 'KEY_SPACE').get('luaOnly'))
        self.assertFalse(prop('Vector3', 'ZERO').get('luaOnly'))
        self.assertTrue(method('GameObject', 'getParticleSystemsInChildren').get('luaOnly'))
        self.assertFalse(method('Vector3', 'lerp').get('luaOnly'))
        only = suggestions.lua_only(api())
        self.assertIn(('Engine', 'deltatime', 'Constant'), only)
        self.assertIn('{"deltatime", "Constant", "Engine.deltatime", "Engine", true}', suggestions.header_text(api()))

    def test_no_bool_true_default_lost(self):
        """LuaBridge reads a missing bool as false: a method bound straight to a C++ function whose
        bool parameter defaults to true loses the default from Lua (actionStart's newRun, loadGLTF's
        changeRootTransform). Such a binding takes std::optional<bool> and value_or(true)."""
        lost = []
        for c in api()['classes']:
            for m in c['methods']:
                # an overload set picks by argument count: its full form gets every argument
                if len(m['overloads']) != 1:
                    continue
                cpp = m['overloads'][0].get('cpp') or {}
                for q in cpp.get('params', []):
                    if q['type'] == 'bool' and q.get('default') == 'true':
                        lost.append(f"{c['name']}.{m['name']}({q['name']})")
        self.assertEqual(lost, [])

    def test_suggestions_header(self):
        text = suggestions.header_text(api())
        self.assertIn('getEngineAPISymbols', text)
        self.assertIn('{"Vector3", "Class", "class Vector3", ""}', text)
        self.assertIn('"CppMethod"', text)


class DocTest(unittest.TestCase):

    def test_repository_docs_pass(self):
        files = doctest.doc_files(REPO)
        self.assertTrue(any(f.endswith('lua-api.md') for f in files))
        failures = doctest.check(files, api(), REPO, compiler=None)
        self.assertEqual(failures, [])

    def test_bad_doc_names_file_line_and_symbol(self):
        path = os.path.join(FIXTURES, 'bad_doc.md')
        failures = doctest.check([path], api(), REPO, compiler=None)
        self.assertTrue(any(f.endswith('bad_doc.md:7: unknown symbol Vector3:nope') for f in failures), failures)
        self.assertTrue(any('unknown symbol Engine.nopeField' in f for f in failures), failures)
        self.assertEqual(len(failures), 2, failures)


if __name__ == '__main__':
    unittest.main()
