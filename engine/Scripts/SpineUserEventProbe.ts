// 用户事件端到端探针（测试用，不提交）：spineboy 的 run 每圈 2 个 footstep。
//   OnStart：列出资产里的事件定义，循环播 run，并给它设 eventThreshold（混出时继续派发）
//   OnUpdate：逐帧读事件，打印用户事件的全部字段；第 90 帧切到 walk（混合 0.4s）看混出期间的事件
export class SpineUserEventProbe extends Behaviour {
    private spine: SpineRenderer = null;
    private frames = 0;
    private user = 0;
    private printed = 0;

    OnStart(): void {
        this.spine = SpineRenderer.Of(this.gameObject);
        if (this.spine == null) {
            console.log("[UserEvt] no SpineRenderer on " + this.gameObject.GetName());
            return;
        }
        const n = this.spine.GetUserEventCount();
        let names = "";
        for (let i = 0; i < n; ++i) {
            names += (i ? ", " : "") + this.spine.GetUserEventName(i);
        }
        console.log("[UserEvt] user events(" + n + "): " + names + "; run = " +
            this.spine.GetAnimationDuration("run").toFixed(4) + "s");
        this.spine.SetAnimation(0, "run", true);
        this.spine.SetEventThreshold(0, 1.0);
        this.spine.SetMix("run", "walk", 0.4);
    }

    OnUpdate(dt: number): void {
        if (this.spine == null) {
            return;
        }
        ++this.frames;
        const n = this.spine.GetEventCount();
        for (let i = 0; i < n; ++i) {
            const type = this.spine.GetEventType(i);
            if (type == "event") {
                ++this.user;
            }
            if (this.printed < 24) {
                ++this.printed;
                let line = "[UserEvt] f" + this.frames + " " + type + " track " + this.spine.GetEventTrack(i) +
                    " anim " + this.spine.GetEventAnimation(i);
                if (type == "event") {
                    line += " name=" + this.spine.GetEventName(i) + " time=" + this.spine.GetEventTime(i).toFixed(4) +
                        " int=" + this.spine.GetEventInt(i) + " float=" + this.spine.GetEventFloat(i) +
                        " string='" + this.spine.GetEventString(i) + "' audio='" + this.spine.GetEventAudioPath(i) +
                        "' vol=" + this.spine.GetEventVolume(i) + " bal=" + this.spine.GetEventBalance(i);
                }
                console.log(line);
            }
        }
        if (this.frames == 90) {
            this.spine.SetAnimation(0, "walk", true);
            console.log("[UserEvt] f90 -> walk (mix 0.4s, run keeps firing while mix < threshold 1)");
        }
        if (this.frames == 200) {
            console.log("[UserEvt] f200 total user events = " + this.user + ", current = " + this.spine.GetCurrentAnimation(0));
        }
    }
}
