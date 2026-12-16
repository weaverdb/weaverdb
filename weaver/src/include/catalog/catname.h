/*-------------------------------------------------------------------------
 *
 * catname.h
 *	  WEAVERDB system catalog relation name definitions.
 *
 *
 * Portions Copyright (c) 1996-2000, PostgreSQL, Inc
 * Portions Copyright (c) 1994, Regents of the University of California
 *
 *
 *
 *-------------------------------------------------------------------------
 */
#ifndef CATNAME_H
#define CATNAME_H



#define  AggregateRelationName "weaver_aggregate"
#define  AccessMethodRelationName "weaver_am"
#define  AccessMethodOperatorRelationName "weaver_amop"
#define  AccessMethodProcedureRelationName "weaver_amproc"
#define  AttributeRelationName "weaver_attribute"
#define  DatabaseRelationName "weaver_database"
#define  SchemaRelationName "weaver_schema"
#define  DescriptionRelationName "weaver_description"
#define  ExtStoreRelationName "weaver_extstore"
#define  GroupRelationName "weaver_group"
#define  IndexRelationName "weaver_index"
#define  InheritProcedureRelationName "weaver_inheritproc"
#define  InheritsRelationName "weaver_inherits"
#define  InheritancePrecidenceListRelationName "weaver_ipl"
#define  LanguageRelationName "weaver_language"
#define  ListenerRelationName "weaver_listener"
#define  LogRelationName "weaver_log"
#define  OperatorClassRelationName "weaver_opclass"
#define  OperatorRelationName "weaver_operator"
#define  ProcedureRelationName "weaver_proc"
#define  RelationRelationName "weaver_class"
#define  RewriteRelationName "weaver_rewrite"
#define  ShadowRelationName "weaver_shadow"
#define  StatisticRelationName "weaver_statistic"
#define  TypeRelationName "weaver_type"
#define  VariableRelationName "weaver_variable"
#define  VersionRelationName "weaver_version"
#define  AttrDefaultRelationName "weaver_attrdef"
#define  RelCheckRelationName "weaver_relcheck"
#define  TriggerRelationName "weaver_trigger"

extern char *SharedSystemRelationNames[];

#endif	 /* CATNAME_H */
