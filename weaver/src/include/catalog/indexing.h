/*-------------------------------------------------------------------------
 *
 * indexing.h
 *	  This include provides some definitions to support indexing
 *	  on system catalogs
 *
 *
 * Portions Copyright (c) 2000-2024, Myron Scott  <myron@weaverdb.org>
 * Portions Copyright (c) 1996-2000, PostgreSQL, Inc
 * Portions Copyright (c) 1994, Regents of the University of California
 *
 *
 *
 *-------------------------------------------------------------------------
 */
#ifndef INDEXING_H
#define INDEXING_H


/*
 * Some definitions for indices on weaver_attribute
 */
#define Num_weaver_aggregate_indices	1
#define Num_weaver_am_indices			1
#define Num_weaver_amop_indices			2
#define Num_weaver_attr_indices			2
#define Num_weaver_attrdef_indices		1
#define Num_weaver_class_indices		2
#define Num_weaver_description_indices	1
#define Num_weaver_extstore_indices		1
#define Num_weaver_group_indices		2
#define Num_weaver_index_indices		1
#define Num_weaver_inherits_indices		1
#define Num_weaver_language_indices		2
#define Num_weaver_listener_indices		1
#define Num_weaver_opclass_indices		2
#define Num_weaver_operator_indices		2
#define Num_weaver_proc_indices			2
#define Num_weaver_relcheck_indices		1
#define Num_weaver_rewrite_indices		2
#define Num_weaver_shadow_indices		2
#define Num_weaver_statistic_indices	1
#define Num_weaver_trigger_indices		3
#define Num_weaver_type_indices			2


/*
 * Names of indices on system catalogs
 */
#define AccessMethodOpidIndex		"weaver_amop_opid_index"
#define AccessMethodStrategyIndex	"weaver_amop_strategy_index"
#define AggregateNameTypeIndex		"weaver_aggregate_name_type_index"
#define AmNameIndex					"weaver_am_name_index"
#define AttrDefaultIndex			"weaver_attrdef_adrelid_index"
#define AttributeRelidNameIndex		"weaver_attribute_relid_attnam_index"
#define AttributeRelidNumIndex		"weaver_attribute_relid_attnum_index"
#define ClassNameIndex				"weaver_class_relname_index"
#define ClassOidIndex				"weaver_class_oid_index"
#define DescriptionObjIndex			"weaver_description_objoid_index"
#define ExtStoreAttnumIndex                   "weaver_extstore_relid_attnum_index"
#define GroupNameIndex				"weaver_group_name_index"
#define GroupSysidIndex				"weaver_group_sysid_index"
#define IndexRelidIndex				"weaver_index_indexrelid_index"
#define InheritsRelidSeqnoIndex		"weaver_inherits_relid_seqno_index"
#define LanguageNameIndex			"weaver_language_name_index"
#define LanguageOidIndex			"weaver_language_oid_index"
#define ListenerRelnamePidIndex		"weaver_listener_relname_pid_index"
#define OpclassDeftypeIndex			"weaver_opclass_deftype_index"
#define OpclassNameIndex			"weaver_opclass_name_index"
#define OperatorNameIndex			"weaver_operator_oprname_l_r_k_index"
#define OperatorOidIndex			"weaver_operator_oid_index"
#define ProcedureNameIndex			"weaver_proc_proname_narg_type_index"
#define ProcedureOidIndex			"weaver_proc_oid_index"
#define RelCheckIndex				"weaver_relcheck_rcrelid_index"
#define RewriteOidIndex				"weaver_rewrite_oid_index"
#define RewriteRulenameIndex		"weaver_rewrite_rulename_index"
#define ShadowNameIndex				"weaver_shadow_name_index"
#define ShadowSysidIndex			"weaver_shadow_sysid_index"
#define StatisticRelidAttnumIndex	"weaver_statistic_relid_att_index"
#define TriggerConstrNameIndex		"weaver_trigger_tgconstrname_index"
#define TriggerConstrRelidIndex		"weaver_trigger_tgconstrrelid_index"
#define TriggerRelidIndex			"weaver_trigger_tgrelid_index"
#define TypeNameIndex				"weaver_type_typname_index"
#define TypeOidIndex				"weaver_type_oid_index"

extern char *Name_weaver_aggregate_indices[];
extern char *Name_weaver_am_indices[];
extern char *Name_weaver_amop_indices[];
extern char *Name_weaver_attr_indices[];
extern char *Name_weaver_attrdef_indices[];
extern char *Name_weaver_class_indices[];
extern char *Name_weaver_description_indices[];
extern char *Name_weaver_extstore_indices[];
extern char *Name_weaver_group_indices[];
extern char *Name_weaver_index_indices[];
extern char *Name_weaver_inherits_indices[];
extern char *Name_weaver_language_indices[];
extern char *Name_weaver_listener_indices[];
extern char *Name_weaver_opclass_indices[];
extern char *Name_weaver_operator_indices[];
extern char *Name_weaver_proc_indices[];
extern char *Name_weaver_relcheck_indices[];
extern char *Name_weaver_rewrite_indices[];
extern char *Name_weaver_shadow_indices[];
extern char *Name_weaver_statistic_indices[];
extern char *Name_weaver_trigger_indices[];
extern char *Name_weaver_type_indices[];


extern char *IndexedCatalogNames[];


/*
 * indexing.c prototypes
 *
 * Functions for each index to perform the necessary scan on a cache miss.
 */
PG_EXTERN void CatalogOpenIndices(int nIndices, char **names, Relation *idescs);
PG_EXTERN void CatalogCloseIndices(int nIndices, Relation *idescs);
PG_EXTERN void CatalogIndexInsert(Relation *idescs,
				   int nIndices,
				   Relation heapRelation,
				   HeapTuple heapTuple);
PG_EXTERN bool CatalogHasIndex(char *catName, Oid catId);

PG_EXTERN HeapTuple AccessMethodOpidIndexScan(Relation heapRelation,...);
PG_EXTERN HeapTuple AccessMethodStrategyIndexScan(Relation heapRelation,...);
PG_EXTERN HeapTuple AggregateNameTypeIndexScan(Relation heapRelation,...);

PG_EXTERN HeapTuple AmNameIndexScan(Relation heapRelation,...);
PG_EXTERN HeapTuple AttributeRelidNameIndexScan(Relation heapRelation,...);
PG_EXTERN HeapTuple AttributeRelidNumIndexScan(Relation heapRelation,...);
PG_EXTERN HeapTuple ClassNameIndexScan(Relation heapRelation,...);
PG_EXTERN HeapTuple ClassNameIndexScan(Relation heapRelation,...);
PG_EXTERN HeapTuple ClassOidIndexScan(Relation heapRelation,...);
PG_EXTERN HeapTuple ExtStoreAttnumIndexScan(Relation heapRelation,...);
PG_EXTERN HeapTuple GroupNameIndexScan(Relation heapRelation,...);
PG_EXTERN HeapTuple GroupSysidIndexScan(Relation heapRelation,...);
extern HeapTuple IndexRelidIndexScan(Relation heapRelation,...);
PG_EXTERN HeapTuple InheritsRelidSeqnoIndexScan(Relation heapRelation,...);
PG_EXTERN HeapTuple LanguageNameIndexScan(Relation heapRelation,...);
PG_EXTERN HeapTuple LanguageOidIndexScan(Relation heapRelation,...);
PG_EXTERN HeapTuple ListenerRelnamePidIndexScan(Relation heapRelation,...);
PG_EXTERN HeapTuple OpclassDeftypeIndexScan(Relation heapRelation,...);
PG_EXTERN HeapTuple OpclassNameIndexScan(Relation heapRelation,...);
PG_EXTERN HeapTuple OperatorNameIndexScan(Relation heapRelation,...);
PG_EXTERN HeapTuple OperatorOidIndexScan(Relation heapRelation,...);
PG_EXTERN HeapTuple ProcedureNameIndexScan(Relation heapRelation,...);
PG_EXTERN HeapTuple ProcedureOidIndexScan(Relation heapRelation,...);
PG_EXTERN HeapTuple RewriteOidIndexScan(Relation heapRelation,...);
PG_EXTERN HeapTuple RewriteRulenameIndexScan(Relation heapRelation,...);
PG_EXTERN HeapTuple ShadowNameIndexScan(Relation heapRelation,...);
PG_EXTERN HeapTuple ShadowSysidIndexScan(Relation heapRelation,...);
PG_EXTERN HeapTuple StatisticRelidAttnumIndexScan(Relation heapRelation,...);
PG_EXTERN HeapTuple TypeNameIndexScan(Relation heapRelation,...);
PG_EXTERN HeapTuple TypeOidIndexScan(Relation heapRelation,...);

/*
 * What follows are lines processed by genbki.sh to create the statements
 * the bootstrap parser will turn into DefineIndex commands.
 *
 * The keyword is DECLARE_INDEX every thing after that is just like in a
 * normal specification of the 'define index' POSTQUEL command.
 */

DECLARE_UNIQUE_INDEX(weaver_aggregate_name_type_index on weaver_aggregate using btree(aggname name_ops, aggbasetype oid_ops));
DECLARE_UNIQUE_INDEX(weaver_am_name_index on weaver_am using btree(amname name_ops));
DECLARE_UNIQUE_INDEX(weaver_amop_opid_index on weaver_amop using btree(amopclaid oid_ops, amopopr oid_ops, amopid oid_ops));
DECLARE_UNIQUE_INDEX(weaver_amop_strategy_index on weaver_amop using btree(amopid oid_ops, amopclaid oid_ops, amopstrategy int2_ops));
/* This following index is not used for a cache and is not unique */
DECLARE_INDEX(weaver_attrdef_adrelid_index on weaver_attrdef using btree(adrelid oid_ops));
DECLARE_UNIQUE_INDEX(weaver_attribute_relid_attnam_index on weaver_attribute using btree(attrelid oid_ops, attname name_ops));
DECLARE_UNIQUE_INDEX(weaver_attribute_relid_attnum_index on weaver_attribute using btree(attrelid oid_ops, attnum int2_ops));
DECLARE_UNIQUE_INDEX(weaver_class_oid_index on weaver_class using btree(oid oid_ops));
DECLARE_UNIQUE_INDEX(weaver_class_relname_index on weaver_class using btree(relname name_ops));
DECLARE_UNIQUE_INDEX(weaver_description_objoid_index on weaver_description using btree(objoid oid_ops));
DECLARE_UNIQUE_INDEX(weaver_extstore_relid_attnum_index on weaver_extstore using btree(extrelid oid_ops, extattnum int2_ops));
DECLARE_UNIQUE_INDEX(weaver_group_name_index on weaver_group using btree(groname name_ops));
DECLARE_UNIQUE_INDEX(weaver_group_sysid_index on weaver_group using btree(grosysid int4_ops));
DECLARE_UNIQUE_INDEX(weaver_index_indexrelid_index on weaver_index using btree(indexrelid oid_ops));
DECLARE_UNIQUE_INDEX(weaver_inherits_relid_seqno_index on weaver_inherits using btree(inhrelid oid_ops, inhseqno int4_ops));
DECLARE_UNIQUE_INDEX(weaver_language_name_index on weaver_language using btree(lanname name_ops));
DECLARE_UNIQUE_INDEX(weaver_language_oid_index on weaver_language using btree(oid oid_ops));
DECLARE_UNIQUE_INDEX(weaver_listener_relname_pid_index on weaver_listener using btree(relname name_ops, listenerpid int4_ops));
/* This column needs to allow multiple zero entries, but is in the cache */
DECLARE_INDEX(weaver_opclass_deftype_index on weaver_opclass using btree(opcdeftype oid_ops));
DECLARE_UNIQUE_INDEX(weaver_opclass_name_index on weaver_opclass using btree(opcname name_ops));
DECLARE_UNIQUE_INDEX(weaver_operator_oid_index on weaver_operator using btree(oid oid_ops));
DECLARE_UNIQUE_INDEX(weaver_operator_oprname_l_r_k_index on weaver_operator using btree(oprname name_ops, oprleft oid_ops, oprright oid_ops, oprkind char_ops));
DECLARE_UNIQUE_INDEX(weaver_proc_oid_index on weaver_proc using btree(oid oid_ops));
DECLARE_UNIQUE_INDEX(weaver_proc_proname_narg_type_index on weaver_proc using btree(proname name_ops, pronargs int2_ops, proargtypes oidvector_ops));
/* This following index is not used for a cache and is not unique */
DECLARE_INDEX(weaver_relcheck_rcrelid_index on weaver_relcheck using btree(rcrelid oid_ops));
DECLARE_UNIQUE_INDEX(weaver_rewrite_oid_index on weaver_rewrite using btree(oid oid_ops));
DECLARE_UNIQUE_INDEX(weaver_rewrite_rulename_index on weaver_rewrite using btree(rulename name_ops));
/*
xDECLARE_UNIQUE_INDEX(weaver_shadow_name_index on weaver_shadow using btree(usename name_ops));
xDECLARE_UNIQUE_INDEX(weaver_shadow_sysid_index on weaver_shadow using btree(usesysid int4_ops));
*/
DECLARE_INDEX(weaver_statistic_relid_att_index on weaver_statistic using btree(starelid oid_ops, staattnum int2_ops));
DECLARE_INDEX(weaver_trigger_tgconstrname_index on weaver_trigger using btree(tgconstrname name_ops));
DECLARE_INDEX(weaver_trigger_tgconstrrelid_index on weaver_trigger using btree(tgconstrrelid oid_ops));
DECLARE_INDEX(weaver_trigger_tgrelid_index on weaver_trigger using btree(tgrelid oid_ops));
DECLARE_UNIQUE_INDEX(weaver_type_oid_index on weaver_type using btree(oid oid_ops));
DECLARE_UNIQUE_INDEX(weaver_type_typname_index on weaver_type using btree(typname name_ops));

DECLARE_UNIQUE_INDEX(weaver_extent_index on weaver_extent using btree(relid oid_ops));

/* now build indices in the initialization scripts */
BUILD_INDICES

#endif	 /* INDEXING_H */
