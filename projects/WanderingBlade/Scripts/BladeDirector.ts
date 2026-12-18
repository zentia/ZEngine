// ===========================================================================
// Wandering Blade - runtime game rules (native 3D, ZGame / QuickJS).
//
// The level (engine/asset/level/wandering_blade.scene) owns the 3D geometry:
// a walled courtyard, stone floor, bamboo fences, six stone wardens and the
// player prefab. This component is attached to the empty GameDirector object
// and drives movement, duels, qi, stance counters and the three chapters.
//
// Controls: WASD move, LeftShift lightfoot sprint, 1/2/3 pick technique,
//           Space or J strike, Q gather qi.
// Stances:  Hard beats Soft, Soft beats Odd, Odd beats Hard (x1.5 / x0.65).
//
// ScriptRegistry derives the component GUID from "scripts/bladedirector.ts";
// the compiled form lives in Intermediate/Scripts/BladeDirector.js.
// ===========================================================================

type Stance = "Hard" | "Soft" | "Odd";

interface Warden {
    go: GameObject;
    hp: number;
    stance: Stance;
    cooldown: number;
    shiftTimer: number;
    active: boolean;
}

const KEY = {
    Space: 32, D1: 49, D2: 50, D3: 51,
    A: 65, D: 68, J: 74, Q: 81, S: 83, W: 87, LeftShift: 340
};

const STANCES: Stance[] = ["Hard", "Soft", "Odd"];
const WARDEN_NAMES = [
    "Blade_Dummy_1", "Blade_Dummy_2", "Blade_Dummy_3",
    "Blade_Dummy_4", "Blade_Dummy_5", "Blade_Dummy_6"
];

export class BladeDirector extends Behaviour {
    private player: GameObject = null;
    private wardens: Warden[] = [];
    private hp = 140;
    private maxHp = 140;
    private qi = 60;
    private maxQi = 60;
    private technique: Stance = "Hard";
    private breach = 0;
    private strikeCooldown = 0;
    private frames = 0;
    private chapter = 1;
    private kills = 0;
    private ready = false;
    private over = false;

    OnStart(): void {
        console.log("[WanderingBlade] Chapter 1 - The Mountain Gate. WASD move, 1/2/3 technique, Space strike, Q gather qi.");
        if (typeof UMG !== "undefined" && UMG.IsLoaded()) {
            console.log("[WanderingBlade] HUD wired: Status=" + UMG.GetWidgetClass("Status") +
                " Health=" + UMG.GetWidgetClass("Health") + " Qi=" + UMG.GetWidgetClass("Qi"));
        }
        console.log("[WanderingBlade] gizmo channel " + (typeof Gizmos === "undefined" ? "unavailable" : "available"));
        this.BindWorld();
    }

    private BindWorld(): boolean {
        this.player = GameObject.Find("Player");
        if (this.player == null) { return false; }
        this.wardens = [];
        for (let i = 0; i < WARDEN_NAMES.length; ++i) {
            const go = GameObject.Find(WARDEN_NAMES[i]);
            if (go != null) {
                this.wardens.push({
                    go: go, hp: 60, stance: STANCES[i % 3],
                    cooldown: 0, shiftTimer: 4 + i, active: i < 3
                });
                go.SetActive(i < 3);
            }
        }
        this.ready = this.wardens.length > 0;
        if (this.ready) {
            console.log("[WanderingBlade] world bound: " + this.wardens.length + " wardens, " + this.wardens.filter(w => w.active).length + " awake.");
        }
        return this.ready;
    }

    private PlayerPos(): Vector3 {
        return this.player.GetTransform().GetPosition();
    }

    private Move(dt: number): void {
        let dx = 0, dy = 0;
        if (Input.GetKey(KEY.W)) { dy += 1; }
        if (Input.GetKey(KEY.S)) { dy -= 1; }
        if (Input.GetKey(KEY.D)) { dx += 1; }
        if (Input.GetKey(KEY.A)) { dx -= 1; }
        if (dx === 0 && dy === 0) { return; }
        const sprint = Input.GetKey(KEY.LeftShift) && this.qi > 4;
        const speed = sprint ? 11 : 5.5;
        if (sprint) { this.qi = Math.max(0, this.qi - 12 * dt); }
        const p = this.PlayerPos();
        const len = Math.sqrt(dx * dx + dy * dy);
        this.player.GetTransform().SetPosition({ x: p.x + dx / len * speed * dt, y: p.y + dy / len * speed * dt, z: p.z });
    }

    private Counter(attack: Stance, guard: Stance): number {
        if (attack === "Hard" && guard === "Soft") { return 1.5; }
        if (attack === "Soft" && guard === "Odd") { return 1.5; }
        if (attack === "Odd" && guard === "Hard") { return 1.5; }
        if (guard === "Hard" && attack === "Soft") { return 0.65; }
        if (guard === "Odd" && attack === "Hard") { return 0.65; }
        if (guard === "Soft" && attack === "Odd") { return 0.65; }
        return 1.0;
    }

    private Strike(): void {
        if (this.strikeCooldown > 0 || this.qi < 6) { return; }
        this.qi -= 6;
        this.strikeCooldown = 0.4;
        const p = this.PlayerPos();
        let hits = 0;
        for (const w of this.wardens) {
            if (!w.active) { continue; }
            const q = w.go.GetTransform().GetPosition();
            const dist = Math.sqrt((p.x - q.x) * (p.x - q.x) + (p.y - q.y) * (p.y - q.y));
            if (dist > 4.5) { continue; }
            const factor = this.Counter(this.technique, w.stance);
            const critical = this.breach >= 4;
            const dmg = Math.round(20 * factor * (critical ? 2 : 1));
            w.hp -= dmg;
            ++hits;
            if (!critical) { this.breach = Math.min(4, this.breach + 1); }
            else { this.breach = 0; }
            console.log("[WanderingBlade] " + this.technique + " vs " + w.stance +
                " x" + factor.toFixed(2) + (critical ? " BREAK" : "") + " -> " + w.go.GetName() + " -" + dmg + " (" + Math.max(0, w.hp) + ")");
            if (w.hp <= 0) {
                w.active = false;
                w.go.SetActive(false);
                ++this.kills;
                console.log("[WanderingBlade] warden felled. total " + this.kills + "/" + this.wardens.length);
                this.AdvanceChapter();
            }
        }
        if (hits === 0) { console.log("[WanderingBlade] strike misses - close within 4.5 units."); }
    }

    private AdvanceChapter(): void {
        if (this.chapter === 1 && this.kills >= 3) {
            this.chapter = 2;
            for (let i = 3; i < this.wardens.length; ++i) {
                this.wardens[i].active = true;
                this.wardens[i].go.SetActive(true);
            }
            console.log("[WanderingBlade] Chapter 2 - The Bamboo Formation. Three more wardens awake.");
        } else if (this.chapter === 2 && this.kills >= this.wardens.length) {
            this.chapter = 3;
            this.over = true;
            console.log("[WanderingBlade] Chapter 3 - The Blade Rests. Court cleared, " + this.frames + " frames, " + this.hp + " hp left.");
        }
    }

    private WardensTick(dt: number): void {
        const p = this.PlayerPos();
        for (const w of this.wardens) {
            if (!w.active) { continue; }
            w.cooldown = Math.max(0, w.cooldown - dt);
            w.shiftTimer -= dt;
            if (w.shiftTimer <= 0) {
                w.shiftTimer = 4;
                w.stance = STANCES[(STANCES.indexOf(w.stance) + 1) % 3];
                console.log("[WanderingBlade] " + w.go.GetName() + " shifts to " + w.stance + ".");
            }
            const t = w.go.GetTransform();
            const q = t.GetPosition();
            const dx = p.x - q.x, dy = p.y - q.y;
            const dist = Math.sqrt(dx * dx + dy * dy);
            if (dist < 2.0) {
                if (w.cooldown <= 0) {
                    w.cooldown = 2.0;
                    const dmg = Math.round(8 * this.Counter(w.stance, this.technique));
                    this.hp -= dmg;
                    console.log("[WanderingBlade] " + w.go.GetName() + " (" + w.stance + ") hits you -" + dmg + " hp (" + Math.max(0, this.hp) + ")");
                    if (this.hp <= 0) { this.Defeat(); return; }
                }
            } else if (dist < 24.0) {
                const step = 1.3 * dt / dist;
                t.SetPosition({ x: q.x + dx * step, y: q.y + dy * step, z: q.z });
            }
        }
    }

    private Defeat(): void {
        this.over = true;
        console.log("[WanderingBlade] The snow falls without a sound. You fell at chapter " + this.chapter + ".");
    }

    // The engine's mesh GBuffer -> tonemap -> combine-UI chain has known output
    // gaps on this build (blank backbuffer). Gizmos writes into DebugDrawManager's
    // one-frame group, which the Vulkan render graph draws straight onto the
    // swapchain after RP2. Drawing the courtyard, wardens and player this way
    // gives a real perspective 3D view driven by the same game state.
    private DrawWorld(): void {
        if (typeof Gizmos === "undefined") { return; }
        Gizmos.color = { r: 0.28, g: 0.45, b: 0.40, a: 1 };
        for (let i = -16; i <= 16; i += 8) {
            Gizmos.DrawLine({ x: i, y: -16, z: 0 }, { x: i, y: 16, z: 0 });
            Gizmos.DrawLine({ x: -16, y: i, z: 0 }, { x: 16, y: i, z: 0 });
        }
        Gizmos.color = { r: 0.62, g: 0.52, b: 0.34, a: 1 };
        for (let i = -12; i <= 12; i += 8) {
            Gizmos.DrawWireCube({ x: i, y: -18, z: 1.6 }, { x: 7, y: 0.8, z: 3.2 });
            Gizmos.DrawWireCube({ x: i, y: 18, z: 1.6 }, { x: 7, y: 0.8, z: 3.2 });
            Gizmos.DrawWireCube({ x: -18, y: i, z: 1.6 }, { x: 0.8, y: 7, z: 3.2 });
            Gizmos.DrawWireCube({ x: 18, y: i, z: 1.6 }, { x: 0.8, y: 7, z: 3.2 });
        }
        for (const w of this.wardens) {
            if (!w.active) { continue; }
            Gizmos.color = w.stance === "Hard" ? { r: 0.85, g: 0.28, b: 0.22, a: 1 }
                : w.stance === "Soft" ? { r: 0.26, g: 0.72, b: 0.65, a: 1 }
                    : { r: 0.60, g: 0.42, b: 0.78, a: 1 };
            const q = w.go.GetTransform().GetPosition();
            Gizmos.DrawWireCube({ x: q.x, y: q.y, z: q.z + 1.2 }, { x: 1.8, y: 1.8, z: 2.4 });
        }
        if (this.player != null) {
            const p = this.PlayerPos();
            Gizmos.color = { r: 0.98, g: 0.86, b: 0.48, a: 1 };
            Gizmos.DrawWireCube({ x: p.x, y: p.y, z: p.z + 1.1 }, { x: 1.3, y: 1.3, z: 2.2 });
            Gizmos.DrawLine({ x: p.x, y: p.y, z: p.z + 2.2 }, { x: p.x, y: p.y + 2.6, z: p.z + 2.2 });
        }
    }

    private Hud(): void {
        if (typeof UMG === "undefined" || !UMG.IsLoaded()) { return; }
        UMG.AddToViewport(1);
        UMG.SetText("Title", "WANDERING BLADE  ·  CHAPTER " + this.chapter);
        UMG.SetText("Status", "HP " + Math.max(0, this.hp) + "/" + this.maxHp +
            "   QI " + Math.round(this.qi) + "/" + this.maxQi +
            "   " + this.technique.toUpperCase() + "   BREACH " + this.breach + "/4" +
            "   WARDENS " + this.kills + "/" + this.wardens.length);
        UMG.SetProgress("Health", Math.max(0, this.hp) / this.maxHp);
        UMG.SetProgress("Qi", this.qi / this.maxQi);
        UMG.SetText("Hint", this.over
            ? "The court is quiet. Close the window or run again."
            : "WASD move | SHIFT sprint | 1/2/3 HARD-SOFT-ODD | SPACE strike | Q gather qi");
    }

    OnUpdate(dt: number): void {
        ++this.frames;
        if (!this.ready) {
            if (this.frames % 30 === 0) { this.BindWorld(); }
            return;
        }
        if (this.over) { this.Hud(); return; }
        this.strikeCooldown = Math.max(0, this.strikeCooldown - dt);
        this.qi = Math.min(this.maxQi, this.qi + 4 * dt);

        if (Input.GetKeyDown(KEY.D1)) { this.technique = "Hard"; console.log("[WanderingBlade] technique: Hard (breaks Soft)"); }
        if (Input.GetKeyDown(KEY.D2)) { this.technique = "Soft"; console.log("[WanderingBlade] technique: Soft (breaks Odd)"); }
        if (Input.GetKeyDown(KEY.D3)) { this.technique = "Odd"; console.log("[WanderingBlade] technique: Odd (breaks Hard)"); }
        if (Input.GetKeyDown(KEY.Q)) { this.qi = Math.min(this.maxQi, this.qi + 18); console.log("[WanderingBlade] gather qi +18"); }

        this.Move(dt);
        if (Input.GetKey(KEY.Space) || Input.GetKeyDown(KEY.J)) { this.Strike(); }
        this.WardensTick(dt);
        this.DrawWorld();
        this.Hud();

        if (this.frames % 300 === 0) {
            console.log("[WanderingBlade] f" + this.frames + " ch" + this.chapter +
                " hp=" + this.hp + " qi=" + Math.round(this.qi) + " stance=" + this.technique +
                " breach=" + this.breach + "/4 kills=" + this.kills);
        }
    }
}
