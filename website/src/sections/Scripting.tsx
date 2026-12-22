import { animate, createTimeline, stagger } from 'animejs';
import { useRef } from 'react';
import { CodeWindow, type CodeFile } from '../components/CodeWindow';
import { ArrowIcon, CppIcon, LuaIcon } from '../components/Icons';
import { useI18n, type Dict } from '../i18n';
import { LINKS } from '../lib/links';
import { useMotion, whenVisible } from '../lib/motion';

// From README.md and docs/mcp/guide/cpp-scripting.md. Only the Lua script's opening comment is prose.
const files = (t: Dict): CodeFile[] => [
    {
        name: 'Mover.lua',
        lang: 'lua',
        code: `-- Mover.lua: ${t.scripting.luaComment}
local Mover = {
    properties = {
        { name = "speed", displayName = "Speed", type = "float", default = 5.0 },
    }
}

function Mover:init()
    self.go = GameObject(self.scene, self.entity)
    RegisterEngineEvent(self, "onUpdate")
end

function Mover:onUpdate()
    local move = Input.getVector("Horizontal", "Vertical")
    local p = self.go.position
    self.go.position = Vector3(p.x + move.x * self.speed * Time.deltaTime, p.y,
                               p.z - move.y * self.speed * Time.deltaTime)
end

return Mover`,
    },
    {
        name: 'Spinner.cpp',
        lang: 'cpp',
        code: `// Spinner.cpp
#include "Spinner.h"
#include "GameObject.h"
#include "Input.h"
#include "Log.h"

using namespace jasperengine;

Spinner::Spinner(Scene* scene, Entity entity): ScriptBase(scene, entity) {
    REGISTER_ENGINE_EVENT(onUpdate);
}

void Spinner::onUpdate() {
    float dt = Engine::getDeltatime();
    if (target) {
        Vector3 p = target->getPosition();
        target->setPosition(p + Vector3(speed * dt, 0, 0));
    }
    if (Input::isKeyPressed(D_KEY_SPACE) && bullet.isValid()) {
        GameObject go = GameObject::instantiate(bullet, Vector3(0, 5, 0), Quaternion());
        if (go) Log::print("spawned %s", go.getName().c_str());
    }
}`,
    },
];

export function Scripting() {
    const { t } = useI18n();
    const s = t.scripting;
    const root = useRef<HTMLElement>(null);

    useMotion(root, (scope) => {
        const el = root.current;
        if (!el || scope.matches.reduce) return;
        const copy = el.querySelector('.split__copy');
        const win = el.querySelector('.code-window');
        if (copy) {
            animate(copy.querySelectorAll('[data-reveal]'), {
                opacity: [0, 1],
                y: [26, 0],
                duration: 1000,
                delay: stagger(80),
                ease: 'out(4)',
                autoplay: whenVisible(copy),
            });
        }
        if (win) {
            // The window settles in, then its lines run in from the left as if typed.
            createTimeline({ autoplay: whenVisible(win, '15%'), defaults: { ease: 'out(4)' } })
                .add(win, { opacity: [0, 1], y: [60, 0], scale: [0.96, 1], duration: 1200 }, 0)
                .add(win.querySelectorAll('.code__line'), {
                    opacity: [0, 1],
                    clipPath: ['inset(0 100% 0 0)', 'inset(0 0% 0 0)'],
                    duration: 520,
                    delay: stagger(45),
                    ease: 'out(2)',
                }, 300);
        }
    });

    return (
        <section className="section" id="scripting" ref={root} aria-labelledby="scripting-title">
            <div className="wrap split">
                <div className="split__copy">
                    <div className="lang-badges" data-reveal aria-hidden="true">
                        <LuaIcon />
                        <CppIcon />
                    </div>
                    <h2 className="h2" id="scripting-title" data-reveal>
                        {s.title}
                    </h2>
                    <p className="lead" data-reveal>
                        {s.lead}
                    </p>
                    <ul className="ticks" data-reveal>
                        {s.ticks.map((tick) => (
                            <li key={tick}>{tick}</li>
                        ))}
                    </ul>
                    <p className="links" data-reveal>
                        <a className="text-link" href={LINKS.luaApi}>
                            {s.luaApi} <ArrowIcon />
                        </a>
                        <a className="text-link" href={LINKS.cpp}>
                            {s.cpp} <ArrowIcon />
                        </a>
                    </p>
                </div>
                <CodeWindow files={files(t)} label={s.window} />
            </div>
        </section>
    );
}
