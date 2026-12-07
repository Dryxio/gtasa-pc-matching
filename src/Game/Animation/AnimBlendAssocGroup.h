// Partial: declarations are added as decompiled units need them.
#pragma once

#include "../Core/dma.h"
#include <stddef.h>
#include <rwcore.h>
#include <rpworld.h>

class CAnimBlendAssociation;
class CAnimBlendStaticAssociation;
class CAnimBlock;

class CAnimBlendAssocGroup
{
    CAnimBlock *m_pAnimBlock;
    CAnimBlendStaticAssociation *m_aAssociationArray;
    int32 m_numAssociations;
    int32 m_idOffset;
    int32 m_grpId;

public:
    CAnimBlendAssocGroup();
    ~CAnimBlendAssocGroup();
    void CreateAssociations(const char *pAnimBlockName);
    void CreateAssociations(const char *pAnimBlockName, const char *pAnimNames, const char *pModelNames,
                            int32 iElementSize);
    void CreateAssociations(const char *pAnimBlockName, RpClump *pClump);
    void CreateAssociations(const char *pAnimBlockName, RpClump *pClump, const char **ppRequiredAnims, int32 num);
    void InitEmptyAssociations(RpClump *pClump);
    void DestroyAssociations();
    CAnimBlendStaticAssociation *GetAnimation(const char *pName);
    CAnimBlendAssociation *CopyAnimation(const char *pName);
    CAnimBlendStaticAssociation *GetAnimation(uint32 id);
    CAnimBlendAssociation *CopyAnimation(uint32 id);
    uint32 GetAnimationId(const char *pName);
    // The inline bodies aren't in the DWARF; from their uses (CAnimManager)
    void SetGroupId(int32 grpId) { m_grpId = grpId; }
    void SetIdOffset(int32 offset) { m_idOffset = offset; }
    bool IsCreated() { return m_aAssociationArray != NULL; }
#if defined(GTA_MP)
    // whether GetAnimation(id) is one of this group's: an id that comes from another game is checked first
    bool MpHasAnimation(uint32 id)
    {
        return IsCreated() && id >= (uint32)m_idOffset && id - (uint32)m_idOffset < (uint32)m_numAssociations;
    }
#endif
    int32 GetNumAnimations() { return m_numAssociations; }
    CAnimBlock *GetAnimBlock() { return m_pAnimBlock; }
};
