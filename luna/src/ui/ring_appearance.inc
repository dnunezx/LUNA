/* Steady schematic for the Appearance page, with the Start ring's colors. */
static void ringAppearanceArcDraw(float sx,float sy,float opacity) {
  enum { SEGMENTS=36, FEATHER_STEPS=3 };
  const uint32_t ribbon=ringRibbonTint(1,ringColorPreset);
  float previousX[FEATHER_STEPS]={0},previousY[FEATHER_STEPS]={0};
  uint64_t previousColor=ribbon;
  for(int i=0;i<=SEGMENTS;i++) {
    const float angle=-2.88f+2.62f*i/SEGMENTS;
    const float c=cosf(angle),s=sinf(angle);
    const float centerX=208+81*c,centerY=343+36*s;
    // Offset across the curve so both edges feather evenly as the arc bends.
    const float normalX=36*c,normalY=81*s;
    const float scale=4.5f/sqrtf(normalX*normalX+normalY*normalY);
    const float dx=normalX*scale,dy=normalY*scale;
    const float x[FEATHER_STEPS]={(centerX-dx)*sx,centerX*sx,(centerX+dx)*sx};
    const float y[FEATHER_STEPS]={(centerY-dy)*sy,centerY*sy,(centerY+dy)*sy};
    const float taper=ringClamp(fminf(i,SEGMENTS-i)/4);
    const uint64_t centerColor=ribbon|((uint64_t)(116*opacity*taper)<<24);
    const uint64_t colors[FEATHER_STEPS]={ribbon,centerColor,ribbon};
    const uint64_t previousColors[FEATHER_STEPS]={ribbon,previousColor,ribbon};
    if(i>0) {
      for(int edge=0;edge<FEATHER_STEPS-1;edge++) {
        const int next=edge+1;
        gsKit_prim_triangle_gouraud(gsGlobal,previousX[edge],previousY[edge],previousX[next],previousY[next],
            x[edge],y[edge],7,previousColors[edge],previousColors[next],colors[edge]);
        gsKit_prim_triangle_gouraud(gsGlobal,x[edge],y[edge],previousX[next],previousY[next],
            x[next],y[next],7,colors[edge],previousColors[next],colors[next]);
      }
    }
    memcpy(previousX,x,sizeof(x));
    memcpy(previousY,y,sizeof(y));
    previousColor=centerColor;
  }
}

void uiRingAppearancePreviewDraw(LunaRingPreviewFocus focus,float opacity) {
  if(opacity<=0)return;
  const float sx=gsGlobal->Width/640.0f,sy=gsGlobal->Height/480.0f;
  const float orbX=350*sx,orbY=323*sy;
  const GSTEST savedTest=*gsGlobal->Test;
  const uint64_t savedBlend=gsGlobal->PrimAlpha;
  const int savedAlpha=gsGlobal->PrimAlphaEnable,savedPabe=gsGlobal->PABE;
  gsKit_set_test(gsGlobal,GS_ZTEST_OFF);
  gsKit_set_test(gsGlobal,GS_ATEST_OFF);
  gsGlobal->PrimAlphaEnable=GS_SETTING_ON;
  gsKit_set_primalpha(gsGlobal,GS_SETREG_ALPHA(0,1,0,1,0),0);
  gsKit_prim_sprite(gsGlobal,98*sx,271*sy,442*sx,375*sy,6,
      glassPresetColor(2,4,8,(int)(128*opacity)));

  ringAppearanceArcDraw(sx,sy,opacity);

  enum { ORB_SEGMENTS=20 };
  static const float radii[]={0,.12f,.28f,.46f,1};
  uint64_t colors[sizeof(radii)/sizeof(*radii)];
  for(unsigned i=0;i<sizeof(radii)/sizeof(*radii);i++) {
    RingOrbLight light=ringOrbProfile(radii[i]);
    colors[i]=GS_SETREG_RGBA((int)(255*light.tint.x),(int)(255*light.tint.y),
        (int)(255*light.tint.z),(int)(128*light.alpha*opacity));
  }
  for(int i=0;i<ORB_SEGMENTS;i++) {
    float a=RING_TAU*i/ORB_SEGMENTS,b=RING_TAU*(i+1)/ORB_SEGMENTS;
    float x1=cosf(a)*45*sx,y1=sinf(a)*45*sy,x2=cosf(b)*45*sx,y2=sinf(b)*45*sy;
    for(unsigned j=1;j<sizeof(radii)/sizeof(*radii);j++) {
      float inner=radii[j-1],outer=radii[j];
      gsKit_prim_triangle_gouraud(gsGlobal,orbX+x1*inner,orbY+y1*inner,
          orbX+x1*outer,orbY+y1*outer,orbX+x2*outer,orbY+y2*outer,7,colors[j-1],colors[j],colors[j]);
      if(j>1)gsKit_prim_triangle_gouraud(gsGlobal,orbX+x1*inner,orbY+y1*inner,
          orbX+x2*outer,orbY+y2*outer,orbX+x2*inner,orbY+y2*inner,7,colors[j-1],colors[j],colors[j-1]);
    }
  }

  if(focus!=LUNA_RING_PREVIEW_NONE) {
    const float markX=focus==LUNA_RING_PREVIEW_RING?208:focus==LUNA_RING_PREVIEW_EXTERIOR?369:350;
    const float markY=focus==LUNA_RING_PREVIEW_RING?312:330;
    const float elbowX=focus==LUNA_RING_PREVIEW_RING?markX-22:markX+28;
    const float endY=focus==LUNA_RING_PREVIEW_INTERIOR?350:290;
    const uint64_t ink=GS_SETREG_RGBA(236,247,255,(int)(96*opacity));
    gsKit_prim_line(gsGlobal,markX*sx,endY*sy,elbowX*sx,endY*sy,7,ink);
    gsKit_prim_line(gsGlobal,markX*sx,endY*sy,markX*sx,markY*sy,7,ink);
    gsKit_prim_sprite(gsGlobal,(markX-2)*sx,(markY-2)*sy,(markX+2)*sx,(markY+2)*sy,7,ink);
  }
  gsKit_set_primalpha(gsGlobal,savedBlend,savedPabe);
  gsGlobal->PrimAlphaEnable=savedAlpha;
  *gsGlobal->Test=savedTest;
  gsKit_set_test(gsGlobal,savedTest.ZTE?GS_ZTEST_ON:GS_ZTEST_OFF);
  gsKit_set_test(gsGlobal,savedTest.ATE?GS_ATEST_ON:GS_ATEST_OFF);
}
