// Memory-card grid navigation. Focus moves in absolute save indices, while
// the camera tracks the first visible row in scene units of one row each.
enum { SAVE_LIFT, SAVE_PLATE, SAVE_LIGHT, SAVE_CHANNELS };
typedef struct {
  int index;
  uint32_t start;
  float from[SAVE_CHANNELS];
} SaveTileMotion;

typedef struct {
  int previous,blocked,pending,repeat;
  int focused;
  SaveTileMotion tile[SAVE_GRID_SLOTS];
  float rowFrom,rowTo,tangent;
  uint32_t rowStart,lastInput;
} SaveGridMotion;

static void saveMotionReset(SaveGridMotion *m,int first,int selected,uint32_t now) {
  *m=(SaveGridMotion){.previous=-1,.focused=selected,.rowFrom=first/3,
      .rowTo=first/3,.rowStart=now,.lastInput=now};
  if(selected>=0)
    m->tile[selected%SAVE_GRID_SLOTS]=(SaveTileMotion){selected,now,{1,1,1}};
}

// Mode-6 timer samples at 60 Hz, normalized to settle at the requested
// duration. For each of N samples at time t in seconds (duration D):
// v += (1-v)*min(1,D/2 + t/D*(1-D/2)*(3*D+1)) / ((N-5)/3 + 2.2).
// Interpolate by elapsed time so PAL and NTSC share one trajectory.
static float saveMotionPhase(uint32_t now,uint32_t start,unsigned duration) {
  static const uint16_t scroll[]={
    0,2105,4557,7315,10336,13574,16979,20503,24096,27711,31304,34834,
    38264,41369,44179,46721,49023,51106,52991,54698,56242,57640,58905,
    60050,61086,62024,62873,63641,64336,64965,65535
  };
  static const uint16_t focus[]={
    0,3569,8817,15385,22826,30657,38415,45699,51841,56629,60360,63268,65535
  };
  unsigned elapsed=lunaAnimationElapsed(LUNA_ANIM_MENU_MOVE,now-start);
  if(elapsed>=duration)return 1;
  const uint16_t *samples=duration==500?scroll:focus;
  unsigned frame=elapsed*60/1000;
  float fraction=(elapsed*60%1000)*.001f;
  return (samples[frame]+fraction*(samples[frame+1]-samples[frame]))/65535.0f;
}

static float saveMotionRow(const SaveGridMotion *m,uint32_t now) {
  float t=saveMotionPhase(now,m->rowStart,500);
  return m->rowFrom+(m->rowTo-m->rowFrom)*t*t*(3-2*t)+m->tangent*t*(1-t)*(1-t);
}

// browser_grid moves both targets in Z with mode 6. Plate alpha and icon
// RGB use separate linear timers, which can outlive several D-pad moves.
static float saveMotionWeight(const SaveGridMotion *m,int index,uint32_t now,int channel) {
  if(index<0)return 0;
  const SaveTileMotion *tile=&m->tile[index%SAVE_GRID_SLOTS];
  if(tile->index!=index)return 0;
  float from=tile->from[channel],to=index==m->focused;
  if(from==to)return to;
  float t;
  if(channel==SAVE_LIFT)t=saveMotionPhase(now,tile->start,200);
  else {
    unsigned duration=channel==SAVE_PLATE?200:1000;
    unsigned elapsed=lunaAnimationElapsed(LUNA_ANIM_MENU_MOVE,now-tile->start);
    if(elapsed>=duration)return to;
    t=(float)elapsed/duration;
  }
  return from+(to-from)*t;
}

static float saveMotionLift(const SaveGridMotion *m,int index,uint32_t now) {
  return saveMotionWeight(m,index,now,SAVE_LIFT);
}

static float saveMotionPlate(const SaveGridMotion *m,int index,uint32_t now) {
  return saveMotionWeight(m,index,now,SAVE_PLATE);
}

static float saveMotionIconLight(const SaveGridMotion *m,int index,uint32_t now) {
  return .8f+.2f*saveMotionWeight(m,index,now,SAVE_LIGHT);
}

static void saveMotionRetarget(SaveGridMotion *m,int index,uint32_t now,int enteringRow) {
  SaveTileMotion tile={.index=index,.start=now};
  for(int i=0;i<SAVE_CHANNELS;i++)tile.from[i]=saveMotionWeight(m,index,now,i);
  // A new row slides into view with the chosen tile already raised.
  if(enteringRow)tile.from[SAVE_LIFT]=1;
  m->tile[index%SAVE_GRID_SLOTS]=tile;
}

// Called once per presented frame. Prime with the current pad after reset so
// opening a card or returning from a dialog cannot trigger a second action.
static int saveMotionInput(SaveGridMotion *m,int *first,int *selected,int count,
                           int held,uint32_t now) {
  const int arrows=PAD_UP|PAD_DOWN|PAD_LEFT|PAD_RIGHT;
  uint32_t previousTime=m->lastInput;
  m->lastInput=now;
  if(m->previous<0)m->blocked=held;
  m->blocked&=held;
  held&=~m->blocked;
  int pressed=held&~m->previous;
  m->previous=held;
  int action=pressed&~arrows;
  if(action || count<=0) {
    m->pending=0;
    return action;
  }

  // Retain a brief tap during the browser's repeat countdown. An ordinary
  // held repeat, unlike a tap, stops immediately when the pad is released.
  if(pressed&arrows)m->pending=pressed&arrows;
  if(m->repeat>0 && --m->repeat)return 0;
  int direction=m->pending?m->pending:held&arrows;
  if(!direction)return 0;
  int current=*selected,next=current;
  if((direction&PAD_UP) && current>=3)next-=3;
  else if((direction&PAD_DOWN) && current/3<(count-1)/3)
    next=current+3<count?current+3:count-1;
  else if((direction&PAD_LEFT) && current%3)next--;
  else if((direction&PAD_RIGHT) && current%3<2 && current+1<count)next++;

  int start=*first;
  if(next<start)start-=3;
  else if(next>=start+9)start+=3;
  int enteringRow=start!=*first;
  if(enteringRow) {
    float row=saveMotionRow(m,now),target=start/3;
    // Fifteen slots allow the three visible rows plus two moving rows.
    // A blocked step waits for space without skipping ahead or snapping.
    float distance=target-row;
    if(fabsf(distance)>2)return 0;
    // Carry the last frame's velocity into the new Hermite move. Convert
    // to phase units, dropping reverse momentum and bounding overshoot.
    float step=saveMotionPhase(now,previousTime,500);
    float velocity=step>0?(row-saveMotionRow(m,previousTime))/step:0;
    m->tangent=distance>0?fminf(3*distance,fmaxf(0,velocity)):
                          fmaxf(3*distance,fminf(0,velocity));
    m->rowFrom=row;
    m->rowTo=target;
    m->rowStart=now;
    *first=start;
    m->repeat=7;
  } else m->repeat=15;
  m->pending=0;
  if(next!=current) {
    saveMotionRetarget(m,current,now,0);
    saveMotionRetarget(m,next,now,enteringRow);
    m->focused=next;
    *selected=next;
  }
  return 0;
}
