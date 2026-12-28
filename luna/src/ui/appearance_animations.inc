enum { AP_MODE,AP_CINEMATIC,AP_INSTANT,AP_SOUND,AP_MOTION_COUNT };
static const struct {
  const char *label;
  LunaAnimation timing;
} appearanceAnimationTimings[] = {
  {"Start menu entrance", LUNA_ANIM_START_ENTRY},
  {"Start menu departure", LUNA_ANIM_START_EXIT},
  {"Start menu selection", LUNA_ANIM_START_MOVE},
  {"View transitions", LUNA_ANIM_VIEW_CHANGE},
};
enum {
  AP_ANIM_EFFECTS = sizeof(appearanceAnimationTimings) / sizeof(*appearanceAnimationTimings),
  AP_ANIM_RESTORE,
  AP_ANIM_ROWS
};

static const char *appearanceAnimationLabel(AppearanceEditor *s,int row) {
  static const char *const labels[]={"Decorative effects","Restore defaults"};
  if(!s->animationEditor)return (const char *const[]){"Animation Mode","Customize Cinematic","Customize Instant","Ambient sound"}[row];
  return row<AP_ANIM_EFFECTS?appearanceAnimationTimings[row].label:labels[row-AP_ANIM_EFFECTS];
}
static const char *appearanceAnimationValue(AppearanceEditor *s,int row) {
  if(!s->animationEditor && row==AP_SOUND)return s->pending.ambientSound?"On":"Off";
  if(!s->animationEditor)return row?"Open":s->pending.animations.mode==LUNA_ANIMATION_CINEMATIC?"Cinematic":"Instant";
  const LunaAnimationProfile *p=&s->pending.animations.profiles[s->animationEditor-1];
  if(row<AP_ANIM_EFFECTS)return (const char *const[]){"Instant","25%","50%","75%","Original","150%","200%"}[p->timing[appearanceAnimationTimings[row].timing]];
  if(row==AP_ANIM_EFFECTS)return (const char *const[]){"Off","Reduced","Full","25%"}[p->effects];
  return "Press X";
}
static const char *appearanceAnimationDescription(AppearanceEditor *s,int row) {
  if(!s->animationEditor && row==AP_SOUND)return "Play ambient music while browsing.";
  if(!s->animationEditor)return row?
    "Changes save automatically.":
    "Both modes use Instant's menu entrance and departure speeds.";
  if(row<AP_ANIM_EFFECTS)return "Choose a percentage of the original duration, or Instant. Input repeat rates stay unchanged.";
  if(row==AP_ANIM_EFFECTS)return "Choose the intensity of decorative orbs, particles, ripples and shimmer.";
  return "Press X to restore this profile's original defaults.";
}
static int appearanceAnimationCanAdjust(AppearanceEditor *s,int row,int direction) {
  return s->animationEditor?(row<AP_ANIM_RESTORE||!direction):(row==AP_MODE||row==AP_SOUND);
}
static void appearanceAnimationAdjust(AppearanceEditor *s,LunaAppearance *a,int row,int direction) {
  if(!s->animationEditor) {
    if(row==AP_SOUND)a->ambientSound^=1;
    else a->animations.mode^=1;
    return;
  }
  LunaAnimationProfile *p=&a->animations.profiles[s->animationEditor-1];
  if(row==AP_ANIM_RESTORE) {lunaAnimationResetProfile(&a->animations,s->animationEditor-1);return;}
  uint32_t *value;
  unsigned count;
  if(row<AP_ANIM_EFFECTS) {value=&p->timing[appearanceAnimationTimings[row].timing];count=LUNA_ANIMATION_TIMING_COUNT;}
  else {value=&p->effects;count=4;}
  *value=(*value+count+direction)%count;
}
