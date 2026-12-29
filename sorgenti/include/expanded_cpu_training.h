#ifndef EXPANDED_CPU_TRAINING_H
#define EXPANDED_CPU_TRAINING_H

#include <stdint.h>
#include "expanded_facility_rules.h"

typedef struct ExpandedCpuTraining {
    float form, morale, fatigue;
    int32_t day, lastMatch, lastSession;
    uint8_t slots, training, fitness, active;
} ExpandedCpuTraining;

int ExpandedCpuTraining_MatchInputs(uint16_t club,int8_t *form,uint8_t *morale,uint8_t *stamina);

typedef struct ExpandedCpuTrainingWork {
    unsigned technicalSessions;
} ExpandedCpuTrainingWork;

static inline float ExpandedCpuTraining_Clamp(float value,float low,float high)
{
    return value<low ? low : value>high ? high : value;
}

static inline uint32_t ExpandedCpuTraining_WeekKey(uint32_t club,int32_t week)
{
    uint32_t key=club^(uint32_t)week*0x9e3779b9u;
    key^=key>>16;
    key*=0x7feb352du;
    key^=key>>15;
    return key;
}

static inline ExpandedCpuTraining ExpandedCpuTraining_Start(int32_t day)
{
    return (ExpandedCpuTraining){65.0f,65.0f,0.0f,day-1,day-10,day-10,0,1,1,1};
}

static inline ExpandedCpuTrainingWork ExpandedCpuTraining_Advance(
    ExpandedCpuTraining *state,int32_t matchDay,uint32_t club,unsigned training,unsigned fitness)
{
    ExpandedCpuTrainingWork work={0};
    training=Expanded_FacilityLevel(training);
    fitness=Expanded_FacilityLevel(fitness);
    for(int32_t day=state->day+1;day<=matchDay;++day) {
        state->fatigue=ExpandedCpuTraining_Clamp(state->fatigue-1.8f-0.45f*fitness,0,100);
        state->form+=(65.0f-state->form)*0.065f;
        state->morale+=(65.0f-state->morale)*0.045f;
        if(day%7==0 || (day==state->day+1 && state->lastMatch==state->day-9)) {
            state->slots=(uint8_t)Expanded_TrainingWeeklySlots(training);
            state->form+=(int)(ExpandedCpuTraining_WeekKey(club,day/7)%9u)-4;
        }
        if(day==matchDay || day-state->lastMatch<=1 || day-state->lastSession<2)
            continue;
        if(state->fatigue>=17.0f) {
            state->lastSession=day;
            state->fatigue-=(11.0f+fitness)*0.5f;
        } else if(state->slots>=2 && (state->form<62.0f || state->morale<62.0f)) {
            state->lastSession=day;
            state->slots-=2;
            if(state->form<state->morale) {
                state->form+=3+(fitness-1u)/2u;
                state->fatigue+=4;
            } else {
                state->morale+=4+(training-1u)/2u;
                state->fatigue+=1;
            }
        } else if(state->slots) {
            state->lastSession=day;
            --state->slots;
            ++work.technicalSessions;
            state->fatigue+=1;
        }
    }
    if(matchDay>state->day)state->day=matchDay;
    return work;
}

/* Return the incremental condition factor relative to neutral match inputs. */
static inline float ExpandedCpuTraining_Effect(const ExpandedCpuTraining *state)
{
    const float effect=(state->form-65.0f)*0.0065f+(state->morale-65.0f)*0.0012f+
                       (4.0f-state->fatigue)*0.0032f;
    return ExpandedCpuTraining_Clamp(2.5f*effect,-0.30f,0.30f);
}

/* Encode the club effect through the existing match condition scales. The
 * stamina input is asymmetric around 65, so carry any excess into form. */
static inline void ExpandedCpuTraining_Inputs(const ExpandedCpuTraining *state,
    int8_t *form,uint8_t *morale,uint8_t *stamina)
{
    const float target=1+ExpandedCpuTraining_Effect(state);
    int ff=(int)ExpandedCpuTraining_Clamp((state->form-65)*1.625f,-24,24);
    const int mf=(int)((state->morale-65)*0.3f);
    const float desiredStamina=1000000.0f*target/((100+ff)*(100+mf))-100;
    const int sf=(int)ExpandedCpuTraining_Clamp(desiredStamina+(desiredStamina<0 ? -0.5f : 0.5f),-21,11);
    if(desiredStamina<-21 || desiredStamina>11) {
        const float correctedForm=1000000.0f*target/((100+sf)*(100+mf))-100;
        ff=(int)ExpandedCpuTraining_Clamp(correctedForm+(correctedForm<0 ? -0.5f : 0.5f),-25,25);
    }
    *form=(int8_t)(4*ff);
    *morale=(uint8_t)(65+3*mf);
    *stamina=(uint8_t)(65+3*sf);
}

static inline void ExpandedCpuTraining_Result(ExpandedCpuTraining *state,int32_t day,
                                               float outcome,float expected)
{
    const float surprise=outcome-expected;
    state->morale=ExpandedCpuTraining_Clamp(state->morale+7.0f*surprise,25,95);
    state->form=ExpandedCpuTraining_Clamp(state->form+5.0f*surprise,35,90);
    state->fatigue=ExpandedCpuTraining_Clamp(
        state->fatigue+(day-state->lastMatch>=4 ? 15.0f : 23.0f),0,100);
    state->lastMatch=day;
}

#endif
